/* The expressions the lowering from the tree covers (lower-tree.h): literals, names, the binary
 * operators, assignment and update of the function's locals, and direct calls of top-level functions.
 * What a case does not know how to lower it refuses, and the function is a compile error. */
#include "lower-tree.h"
#include "hints.h"
#include "regexp.h"
#include "number.h"

/* A member_or_call frame's state[1]: a direct call of a top-level function, a chain of a value, or
 * a call of one of the library's names (lower-tree-library.c), or a call of a Math method or of Number. */
enum { TA_TREE_CHAIN_DIRECT = 1, TA_TREE_CHAIN_VALUE = 2, TA_TREE_CHAIN_LIBRARY = 3,
    TA_TREE_CHAIN_MATH = 4, TA_TREE_CHAIN_STATIC = 5 };

/* What a chain's state[0] holds besides a pending member's key, an IR node (whose index never reaches
 * these bits): a collection method's row + 1 (ta_tree_collection_call), or the local an optional
 * method call keeps its receiver in (ta_tree_optional). */
enum { TA_TREE_COLLECTION_METHOD = 0x40000000, TA_TREE_KEPT_RECEIVER = 0x20000000,
    TA_TREE_FLAGS = TA_TREE_COLLECTION_METHOD | TA_TREE_KEPT_RECEIVER };

/* What a target's chain makes where it ends (ta_tree_lowering's reference_use). */
enum { TA_TREE_REFERENCE_DELETE = 1, TA_TREE_REFERENCE_METHOD = 2 };

/* Whether the frame below the walk's top is a chain whose first call is settled on entering. */
static bool ta_tree_settled_call(const ta_tree_lowering *lowering)
{
    if (lowering->frame_count < 2) return false;
    const ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    return chain->symbol == TA_GRAMMAR_member_or_call &&
        (chain->state[1] == TA_TREE_CHAIN_DIRECT || chain->state[1] == TA_TREE_CHAIN_LIBRARY ||
         chain->state[1] == TA_TREE_CHAIN_STATIC);
}

/* Whether the frame below the walk's top is a chain of a Math method or of Number. */
static bool ta_tree_math_chain(const ta_tree_lowering *lowering)
{
    return lowering->frame_count >= 2 && (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).symbol == TA_GRAMMAR_member_or_call &&
        (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).state[1] == TA_TREE_CHAIN_MATH;
}

/* A literal as written at the node: a number, a string (quoted) or a regular expression; false
 * for any other node. */
static bool ta_tree_literal(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_literal *literal)
{
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node);
    uint8_t kind = symbol == TA_GRAMMAR_number ? TA_LITERAL_NUMBER : symbol == TA_GRAMMAR_string ? TA_LITERAL_STRING :
        symbol == TA_GRAMMAR_regex ? TA_LITERAL_REGEX : TA_WORD;
    *literal = (ta_literal){.text = ta_tree_text(lowering, node), .kind = kind};
    return kind != TA_WORD && literal->text.length != 0;
}

/* Whether a number literal is a BigInt's: its digits end with n (12.9.3). */
static bool ta_tree_bigint_text(ta_bytes text)
{
    return text.length > 1 && text.data[text.length - 1] == 'n';
}

/* A BigInt literal (ECMA-262, 12.9.3 and 12.9.3.1: a decimal, 0x, 0o or 0b literal, with numeric
 * separators, before its n): its magnitude in the image's data, big-endian with no leading zero
 * byte, as bigint_literal reads it. The digits are multiplied in place at the end of the data, least
 * significant byte first, then the bytes are reversed: no workspace but the data's own. */
static bool ta_tree_bigint(ta_tree_lowering *lowering, ta_bytes text)
{
    ta_buffer *data = &lowering->program->data;
    uint8_t *bytes = data->data + data->length;
    size_t room = data->capacity - data->length, count = 0, at = 0;
    if (room > TA_BIGINT_BYTES) room = TA_BIGINT_BYTES;
    uint32_t radix = 10;
    if (text.length > 2 && text.data[0] == '0') {
        uint8_t prefix = (uint8_t)(text.data[1] | 0x20);
        radix = prefix == 'x' ? 16 : prefix == 'o' ? 8 : prefix == 'b' ? 2 : 10;
        if (radix != 10) at = 2;
    }
    for (; at + 1 < text.length; ++at) {
        uint8_t letter = text.data[at];
        if (letter == '_') continue;
        uint32_t carry = letter <= '9' ? (uint32_t)(letter - '0') : (uint32_t)((letter | 0x20) - 'a') + 10;
        if (carry >= radix) return false;
        for (size_t index = 0; index < count; ++index) {
            uint32_t wide = bytes[index] * radix + carry;
            bytes[index] = (uint8_t)wide;
            carry = wide >> 8;
        }
        for (; carry != 0; carry >>= 8) {
            if (count == room) return false;
            bytes[count++] = (uint8_t)carry;
        }
    }
    for (size_t low = 0, high = count; low + 1 < high; ++low, --high) {
        uint8_t byte = bytes[low];
        bytes[low] = bytes[high - 1];
        bytes[high - 1] = byte;
    }
    /* Above the literal base, as a string literal's reference: a linked image's data is its own. */
    uint32_t offset = (uint32_t)data->length + lowering->program->literal_base;
    data->length += count;
    lowering->program->export_memory = true;
    ta_ir *ir = &lowering->ir;
    uint32_t arguments[2] = {ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_BOOLEAN}),
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)count, .type = TA_BOOLEAN})};
    return ta_tree_push(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIGINT_LITERAL,
        .type = TA_BIGINT, .arguments = {arguments, 2}}));
}

static bool ta_tree_number(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_literal token;
    double value;
    if (!ta_tree_literal(lowering, &frame->node, &token) || token.kind != TA_LITERAL_NUMBER) return false;
    if (ta_tree_bigint_text(token.text)) return ta_tree_bigint(lowering, token.text);
    if (!ta_parse_number(token.text, TA_NUMBER_SOURCE, &value)) return false;
    return ta_tree_push(lowering, ta_ir_f64_const(&lowering->ir, (ta_ir_f64_const_fields){.f64 = value}));
}

/* A regular expression literal (ECMA-262, 13.2.7.3): a new RegExp object each evaluation, of the
 * pattern ta_collect_regexes compiled before lowering, found by its source and flags. */
static bool ta_tree_regex(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_literal token;
    ta_regex_request request;
    if (!ta_tree_literal(lowering, &frame->node, &token) || token.kind != TA_LITERAL_REGEX || !ta_regex_literal(token.text, &request))
        return false;
    ta_compiled_pattern *pattern = ta_pattern_at(lowering->program, request);
    if (pattern == NULL) return false;
    ta_ir *ir = &lowering->ir;
    if (lowering->program->linked) {
        /* A linked image has no pattern section: the running realm's %RegExp% makes it from its
         * source and flags, which compiling already checked (an early error stays one). A call the
         * code makes of a native it names (call_native_pair), not of one it holds, which in a guest
         * realm would be the program realm's (ta_call_native). */
        uint32_t site = ta_tree_site(lowering, &frame->node);
        size_t flags = 2 + request.pattern.length;
        uint32_t source = ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_LITERAL_REGEX, .text = request.pattern}, site);
        uint32_t letters = ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_LITERAL_REGEX, .text = {token.text.data + flags, token.text.length - flags}}, site);
        if (!source || !letters) return false;
        uint32_t receiver = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        uint32_t regexp = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_NATIVE_GLOBAL_REGEXP, .type = TA_NATIVE});
        return ta_tree_push(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CALL_NATIVE_PAIR,
            .type = TA_DYNAMIC, .arguments = {(uint32_t[]){receiver, regexp, source, letters}, 4}}));
    }
    uint32_t descriptor = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)pattern->descriptor, .type = TA_BOOLEAN});
    return ta_tree_push(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REGEXP_NEW,
        .type = TA_RECORD, .arguments = {(uint32_t[]){descriptor}, 1}}));
}

static bool ta_tree_string(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_literal token;
    uint32_t offset;
    if (!ta_tree_literal(lowering, &frame->node, &token) || token.kind != TA_LITERAL_STRING ||
        !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = token}, &offset)) return false;
    return ta_tree_push(lowering, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}));
}

/* The value types a call's argument takes as they are, boxed where the callee wants a dynamic one:
 * a number, undefined, and every i32 word (a boolean, null, a handle of its kind; box_handle). */
static bool ta_tree_operand(uint8_t type)
{
    return type != TA_F32 && type != TA_I64;
}

/* A call of an intrinsic of a known result type; its arguments are converted by the representation
 * pass to what the signature takes. */
static uint32_t ta_tree_intrinsic(ta_ir *ir, const ta_ir_call_intrinsic_fields *fields)
{
    return ta_ir_call_intrinsic(ir, *fields);
}

/* An i32 operand of an intrinsic: a constant of the signature's own type code. */
static uint32_t ta_tree_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

/* What an operation is given: its opcode (the operator tables'), its operands and its throw site. */
typedef struct {
    uint8_t opcode;
    uint32_t left, right, site;
} ta_tree_operation_input;

/* The types an operation takes as they are; the rest (a BigInt, a handle of a known kind,
 * undefined) are boxed first (ta_tree_operation). */
static bool ta_tree_scalar(uint8_t type)
{
    return type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC || type == TA_NULL;
}

static uint32_t ta_tree_negated(ta_ir *ir, uint32_t test, bool negate)
{
    return negate ? ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = test}) : test;
}

/* The value undefined: the tagged void. */
static uint32_t ta_tree_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

/* The value kept in a temporary while a test reads it: local.tee on its way in, local.get after. */
typedef struct {
    uint32_t local;
    uint8_t type;
} ta_tree_kept;

static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type);

static uint32_t ta_tree_keep(ta_tree_lowering *lowering, uint32_t value, ta_tree_kept *kept)
{
    kept->type = lowering->ir.nodes[value].type;
    kept->local = ta_tree_temporary(lowering, kept->type);
    if (kept->local == UINT32_MAX) return 0;
    return ta_ir_local_tee(&lowering->ir, (ta_ir_local_tee_fields){.local = kept->local, .variable = kept->type, .value = value});
}

static uint32_t ta_tree_kept_value(ta_ir *ir, const ta_tree_kept *kept)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept->local, .type = kept->type});
}

/* A value whose consumer only needs effects and exceptions: keep a void or never value as it is,
 * and drop any value the statement would discard. */
static uint32_t ta_tree_discard_value(ta_ir *ir, uint32_t value)
{
    if (value == 0 || ir->failed) return 0;
    uint8_t type = ir->nodes[value].type;
    return type == TA_VOID || type == TA_IR_NEVER ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
}

/* ToBoolean of a value used as a condition; a value that never completes stays never. */
static uint32_t ta_tree_truth_result(ta_tree_lowering *lowering, uint32_t value, uint32_t site)
{
    if (value != 0 && lowering->ir.nodes[value].type == TA_IR_NEVER) return value;
    return ta_tree_truth(lowering, value, site);
}

/* Whether a tagged value is undefined or null: first, its first read (a local.tee or local.get of
 * the local kept names), compared with undefined, then the kept local with null. */
static uint32_t ta_tree_nullish(ta_ir *ir, uint32_t first, const ta_tree_kept *kept)
{
    if (first == 0) return 0;
    uint32_t is_void = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN, .left = first,
        .right = ta_tree_undefined(ir)});
    uint32_t is_null = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_kept_value(ir, kept),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC})});
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_OR, .type = TA_BOOLEAN, .left = is_void, .right = is_null});
}

/* Whether a node is the literal null or the value undefined, as constants. */
static bool ta_tree_nullish_constant(const ta_ir *ir, uint32_t node)
{
    const ta_ir_node *at = &ir->nodes[node];
    if (at->kind == TA_IR_I32_CONST) return at->type == TA_NULL;
    return at->kind == TA_IR_I64_CONST && (at->bits == ta_tag_prefix(TA_NULL) || at->bits == ta_tag_prefix(TA_VOID));
}

/* The type name (TA_NAME_*) a string constant spells, TA_NAME_COUNT for another constant's text, and
 * TA_NAME_COUNT + 1 for a node that is no string constant. */
static unsigned ta_tree_type_name_constant(const ta_tree_lowering *lowering, uint32_t node)
{
    const ta_ir_node *at = &lowering->ir.nodes[node];
    if (at->kind != TA_IR_I32_CONST || at->type != TA_STRING) return TA_NAME_COUNT + 1;
    int32_t word = (int32_t)(uint32_t)at->bits;
    if (word >= TA_NAME_REFERENCE && word < TA_NAME_REFERENCE + TA_NAME_COUNT) return (unsigned)(word - TA_NAME_REFERENCE);
    const ta_program *program = lowering->body->program;
    uint32_t start = (uint32_t)word - program->literal_base;
    if ((uint32_t)word < program->literal_base || start + 4u > program->data.length) return TA_NAME_COUNT + 1;
    const uint8_t *entry = program->data.data + start;
    ta_bytes units = {entry + 4, 2u * ((uint32_t)entry[0] | (uint32_t)entry[1] << 8 | (uint32_t)entry[2] << 16 | (uint32_t)entry[3] << 24)};
    if (units.length > program->data.length - start - 4u) return TA_NAME_COUNT + 1;
    for (unsigned name = 0; name < TA_NAME_COUNT; ++name)
        if (ta_equal(units, ta_type_name_units(name))) return name;
    return TA_NAME_COUNT;
}

/* typeof x compared with a string constant: its type name's word compared with the one typeof gives,
 * no string comparison; a constant that names no type is never equal, typeof still evaluated. */
static uint32_t ta_tree_typeof_test(ta_tree_lowering *lowering, const uint32_t operands[2], bool negate)
{
    ta_ir *ir = &lowering->ir;
    for (unsigned side = 0; side < 2; ++side) {
        const ta_ir_node *call = &ir->nodes[operands[side]];
        unsigned name = ta_tree_type_name_constant(lowering, operands[1 - side]);
        if (call->kind != TA_IR_CALL_INTRINSIC || call->index != TA_INTRINSIC_VALUE_TYPEOF || name > TA_NAME_COUNT) continue;
        if (name == TA_NAME_COUNT)
            return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){
                ta_ir_drop(ir, (ta_ir_drop_fields){.value = operands[side]}), ta_tree_word(ir, negate)}, 2}});
        return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = negate ? TA_IR_OP_I32_NE : TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
            .left = operands[side], .right = ta_tree_word(ir, TA_NAME_REFERENCE + (int32_t)name)});
    }
    return 0;
}

/* A binary operation by its operands' types; 0 when it is not lowered. */
static uint32_t ta_tree_operation(ta_tree_lowering *lowering, const ta_tree_operation_input *input)
{
    ta_ir *ir = &lowering->ir;
    uint32_t left = input->left, right = input->right, site = input->site;
    if (left == 0 || right == 0) return 0;
    uint8_t opcode = input->opcode, lt = ir->nodes[left].type, rt = ir->nodes[right].type;
    /* Any other operand (a BigInt, an object of a known kind, undefined) is boxed: the tagged
     * operations take every value. */
    if (!ta_tree_scalar(lt)) {
        if (!ta_tree_operand(lt) || (left = ta_ir_box(ir, left, site)) == 0) return 0;
        lt = TA_DYNAMIC;
    }
    if (!ta_tree_scalar(rt)) {
        if (!ta_tree_operand(rt) || (right = ta_ir_box(ir, right, site)) == 0) return 0;
        rt = TA_DYNAMIC;
    }
    /* A numeric operator but + between a Number and a tagged value: the tagged one's ToNumber, then
     * the Numbers' operation. Its ToNumeric would give a BigInt only to throw the TypeError mixing
     * throws, which ToNumber throws as well (13.15.3 ApplyStringOrNumericBinaryOperator). A tagged
     * left converts only after the right is evaluated, so only before a right without effects: a
     * constant or a local. */
    uint8_t right_kind = ir->nodes[right].kind;
    if ((ta_bitwise_operator(opcode) || opcode == TA_IR_OP_F64_SUB || opcode == TA_IR_OP_F64_MUL || opcode == TA_IR_OP_F64_DIV ||
         opcode == TA_NUMERIC_REMAINDER || opcode == TA_NUMERIC_POWER) &&
        ((lt == TA_NUMBER && rt == TA_DYNAMIC) ||
         (lt == TA_DYNAMIC && rt == TA_NUMBER && (right_kind == TA_IR_F64_CONST || right_kind == TA_IR_LOCAL_GET)))) {
        uint32_t *tagged = lt == TA_DYNAMIC ? &left : &right;
        *tagged = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NUMERIC_PLUS,
            .type = TA_NUMBER, .site = site, .arguments = {(uint32_t[]){*tagged}, 1}});
        if (*tagged == 0) return 0;
        lt = rt = TA_NUMBER;
    }
    bool numbers = lt == TA_NUMBER && rt == TA_NUMBER, dynamic = lt == TA_DYNAMIC || rt == TA_DYNAMIC;
    if (ta_bitwise_operator(opcode)) {
        if (numbers) {
            uint32_t word = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){left}, 1}}),
                .right = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){right}, 1}})});
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = opcode == TA_IR_OP_I32_SHR_U ? TA_IR_OP_F64_CONVERT_I32_U : TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
        }
        uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, ta_ir_runtime_operation(opcode))}, 3}});
        return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    }
    switch (opcode) {
    case TA_IR_OP_F64_ADD:
        if (numbers) break;
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CONCAT, .type = TA_STRING,
                .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
        {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ADD,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
            if (lt == TA_STRING || rt == TA_STRING) return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_STRING, .operand = value});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_IR_OP_F64_SUB: case TA_IR_OP_F64_MUL: case TA_IR_OP_F64_DIV: case TA_NUMERIC_REMAINDER: case TA_NUMERIC_POWER:
        if (numbers) {
            if (opcode == TA_NUMERIC_REMAINDER || opcode == TA_NUMERIC_POWER)
                return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = opcode == TA_NUMERIC_POWER ?
                    TA_INTRINSIC_NUMBER_POWER : TA_INTRINSIC_NUMBER_REMAINDER, .type = TA_NUMBER, .site = site,
                    .arguments = {(uint32_t[]){left, right}, 2}});
            break;
        } else {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, ta_ir_runtime_operation(opcode))}, 3}});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_IR_OP_F64_LT: case TA_IR_OP_F64_GT: case TA_IR_OP_F64_LE: case TA_IR_OP_F64_GE:
        if (numbers) break;
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_RELATIONAL, .type = TA_BOOLEAN,
            .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, ta_ir_runtime_operation(opcode))}, 3}});
    case TA_ABSTRACT_EQ: case TA_ABSTRACT_NE: {
        /* A tagged value == null or undefined: whether it is null or undefined (7.2.15 steps 2 and 3;
         * no object here is [[IsHTMLDDA]]), two compares instead of a call. */
        bool null_left = ta_tree_nullish_constant(ir, left), null_right = ta_tree_nullish_constant(ir, right);
        if (null_left != null_right && (null_left ? rt : lt) == TA_DYNAMIC) {
            ta_tree_kept kept;
            uint32_t test = ta_tree_nullish(ir, ta_tree_keep(lowering, null_left ? right : left, &kept), &kept);
            return test ? ta_tree_negated(ir, test, opcode == TA_ABSTRACT_NE) : 0;
        }
        /* A string constant == a tagged value: strict equality when the value is a string (7.2.15
         * step 1), which the register machine compares without a call; the full comparison else. */
        bool constant_left = lt == TA_STRING && ir->nodes[left].kind == TA_IR_I32_CONST;
        bool constant_right = rt == TA_STRING && ir->nodes[right].kind == TA_IR_I32_CONST;
        if ((constant_left && rt == TA_DYNAMIC) || (constant_right && lt == TA_DYNAMIC)) {
            uint32_t text = constant_left ? left : right;
            ta_tree_kept kept;
            uint32_t value = ta_tree_keep(lowering, constant_left ? right : left, &kept);
            if (value == 0) return 0;
            uint32_t string = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING,
                    .site = site, .arguments = {(uint32_t[]){value}, 1}}),
                .right = ta_tree_word(ir, TA_NAME_REFERENCE + (int32_t)TA_NAME_STRING)});
            uint32_t copy = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(uint32_t)ir->nodes[text].bits, .type = TA_STRING});
            uint32_t strict = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){text, ta_tree_kept_value(ir, &kept)}, 2}});
            uint32_t loose = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_LOOSE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){copy, ta_tree_kept_value(ir, &kept)}, 2}});
            uint32_t test = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .site = site, .condition = string,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&strict, 1}}),
                .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&loose, 1}})});
            return ta_tree_negated(ir, test, opcode == TA_ABSTRACT_NE);
        }
        if (lt != rt || lt == TA_DYNAMIC)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_LOOSE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), opcode == TA_ABSTRACT_NE);
        opcode = opcode == TA_ABSTRACT_EQ ? TA_IR_OP_F64_EQ : TA_IR_OP_F64_NE;
    }
        /* fall through: equal known types compare as strict equality does. */
    case TA_IR_OP_F64_EQ: case TA_IR_OP_F64_NE: {
        bool negate = opcode == TA_IR_OP_F64_NE;
        if (numbers) break;
        if ((lt == TA_DYNAMIC && rt == TA_NUMBER) || (lt == TA_NUMBER && rt == TA_DYNAMIC)) {
            /* Non-number tags are NaN encodings: numeric equality is strict equality here. */
            if (lt == TA_DYNAMIC) left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = left});
            else right = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = right});
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN, .left = left, .right = right});
        }
        if (dynamic) {
            uint8_t known = lt == TA_DYNAMIC ? rt : lt;
            bool singleton = known == TA_VOID || known == TA_NULL || known == TA_BOOLEAN ||
                (ir->nodes[left].kind == TA_IR_I64_CONST && (ta_tag_kind(ir->nodes[left].bits) == TA_VOID ||
                    ta_tag_kind(ir->nodes[left].bits) == TA_NULL || ta_tag_kind(ir->nodes[left].bits) == TA_BOOLEAN)) ||
                (ir->nodes[right].kind == TA_IR_I64_CONST && (ta_tag_kind(ir->nodes[right].bits) == TA_VOID ||
                    ta_tag_kind(ir->nodes[right].bits) == TA_NULL || ta_tag_kind(ir->nodes[right].bits) == TA_BOOLEAN));
            if (singleton)
                return ta_tree_negated(ir, ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
                    .left = ta_ir_box(ir, left, 0), .right = ta_ir_box(ir, right, 0)}), negate);
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        }
        uint32_t typeof_test = lt == TA_STRING && rt == TA_STRING ? ta_tree_typeof_test(lowering, (uint32_t[]){left, right}, negate) : 0;
        if (typeof_test) return typeof_test;
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        if (lt == rt && lt == TA_BOOLEAN)
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = negate ? TA_IR_OP_I32_NE : TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
                .left = left, .right = right});
        /* Two different known types, or two singletons: the answer is known; both still run. */
        uint32_t answer = ta_tree_word(ir, (lt == rt) != negate);
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = left}), ta_ir_drop(ir, (ta_ir_drop_fields){.value = right}), answer}, 3}});
    }
    default:
        return 0;
    }
    bool comparison = opcode >= TA_IR_OP_F64_EQ && opcode <= TA_IR_OP_F64_GE;
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = comparison ? TA_BOOLEAN : TA_NUMBER, .left = left, .right = right});
}

/* A module's binding read: its global, after the check that it is initialized when it has one. */
static uint32_t ta_tree_module_read(ta_ir *ir, const ta_module_binding *binding, uint32_t site)
{
    uint32_t read = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = binding->type});
    if (!binding->writable) ta_ir_fix_global(ir, binding->index);
    if (binding->flag) {
        uint32_t flag = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->flag - 1, .type = TA_BOOLEAN});
        uint32_t check = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_MODULE_INITIALIZED,
            .type = TA_VOID, .site = site, .arguments = {(uint32_t[]){flag}, 1}});
        read = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = binding->type, .body = {(uint32_t[]){check, read}, 2}});
    }
    /* A const that holds an array literal's array: read as the array (boxed again, the word read). */
    if (binding->holds != TA_ARRAY) return read;
    return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_ARRAY, .operand = read});
}

/* A planned global (d-planned-globals): the global object's property when the program defined one,
 * else refused when this code runs (planned_global, UNSUPPORTED naming the feature), never at compile time. */
typedef struct ta_tree_planned {
    size_t index;
    uint32_t key;
    uint32_t site;
} ta_tree_planned;

static uint32_t ta_tree_planned_read(ta_tree_lowering *lowering, ta_tree_planned planned)
{
    ta_ir *ir = &lowering->ir;
    uint32_t has = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = planned.site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)planned.key,
        .type = TA_STRING}), ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
        .type = TA_RECORD, .site = planned.site})}, 2}});
    uint32_t refuse = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_PLANNED_GLOBAL, .type = TA_DYNAMIC, .site = planned.site,
        .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)planned.index)}, 1}})});
    uint32_t missing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = planned.site,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = has}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){refuse}, 1}})});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_READ_FIELD,
        .type = TA_DYNAMIC, .site = planned.site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = planned.site}), ta_tree_word(ir, (int32_t)planned.key)}, 2}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){missing, read}, 2}});
}

/* A global the source does not declare: a built-in the realm starts with, the script environment,
 * or the global object's property, a ReferenceError when it has none; a planned global is refused where it runs. */
static uint32_t ta_tree_global_read(ta_tree_lowering *lowering, ta_bytes name, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    /* A session variable (a chart's datamodel), before the global environment. */
    ta_tree_name session = ta_tree_session_name(lowering, name);
    if (session.kind == TA_TREE_NAME_SESSION) return ta_tree_session_read(lowering, &session);
    for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i) {
        if (!ta_equal(name, ta_text(ta_native_method_at(ta_initial_globals[i])->name))) continue;
        /* A built-in's source reads the realm's own, whatever the program wrote (d-patched-builtins). */
        if (lowering->program->builtins)
            return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | ta_initial_globals[i], .type = TA_DYNAMIC});
        return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)ta_initial_globals[i])}, 1}});
    }
    /* Nor does it read the global object, which a program may have changed (d-bc-builtins). */
    if (lowering->program->builtins) {
        ta_error(lowering->place, "a built-in's source reads a global that is not one of the realm's own built-ins");
        return 0;
    }
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = name}}, &key)) return 0;
    for (size_t i = 0; i < sizeof ta_planned_globals / sizeof ta_planned_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_planned_globals[i]))) return ta_tree_planned_read(lowering, (ta_tree_planned){i, key, site});
    if (lowering->program->script_entries || lowering->compilation->wrapped.body_close || ta_equal(name, ta_text("Number")) || ta_equal(name, ta_text("BigInt")) ||
        ta_equal(name, ta_text("String")) || ta_equal(name, ta_text("Object")))
        return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SCRIPT_ENVIRONMENT,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)key), ta_tree_word(ir, TA_ENV_READ)}, 2}});
    /* The ReferenceError's message: the name and " is not defined", interned. */
    static const char suffix[] = " is not defined";
    uint8_t text[128];
    if (name.length + sizeof suffix - 1 > sizeof text) return 0;
    ta_copy(text, name.data, name.length);
    ta_copy(text + name.length, suffix, sizeof suffix - 1);
    uint32_t message;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = {text, name.length + sizeof suffix - 1}}}, &message)) return 0;
    lowering->program->exception_tag = true;
    uint32_t object = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
        .type = TA_RECORD, .site = site});
    uint32_t has = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
        object}, 2}});
    uint32_t missing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = has}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_throw_error(ir,
            (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message, .site = site})}, 1}})});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_READ_FIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site}), ta_tree_word(ir, (int32_t)key)}, 2}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){missing, read}, 2}});
}

/* A read in a binding's dead zone: a ReferenceError naming it, as a value no one reads. */
uint32_t ta_tree_dead_zone_throw(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_ir *ir = &lowering->ir;
    ta_bytes name = ta_tree_text(lowering, node);
    static const char prefix[] = "Cannot access ", suffix[] = " before initialization";
    uint8_t text[128];
    if (name.length + sizeof prefix + sizeof suffix - 2 > sizeof text) return 0;
    ta_copy(text, prefix, sizeof prefix - 1);
    ta_copy(text + sizeof prefix - 1, name.data, name.length);
    ta_copy(text + sizeof prefix - 1 + name.length, suffix, sizeof suffix - 1);
    uint32_t message;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = {text, name.length + sizeof prefix + sizeof suffix - 2}}}, &message)) return 0;
    lowering->program->exception_tag = true;
    uint32_t site = ta_tree_site(lowering, node);
    uint32_t thrown = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR,
        .message = (int32_t)message, .site = site});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){thrown, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})}, 2}});
}

/* A name no declaration of the program binds: undefined, NaN or Infinity, a top-level function or
 * module name (0, read elsewhere), else a global. */
typedef struct {
    ta_bytes text;
    uint32_t site;
} ta_tree_unbound;

static uint32_t ta_tree_unbound_value(ta_tree_lowering *lowering, const ta_tree_unbound *name);

/* An identifier's text as its name: an escaped one (\u0061sync) decoded into scratch, which the
 * caller gives back. False for a name beyond ASCII, which no global's name is. */
static bool ta_tree_ascii_name(ta_arena *scratch, ta_bytes *text)
{
    size_t i = 0;
    while (i < text->length && text->data[i] != '\\') ++i;
    if (i == text->length) return true;
    ta_buffer units = {ta_allocate(scratch, text->length * 2, 1), text->length * 2, 0};
    uint8_t *ascii = ta_allocate(scratch, text->length, 1);
    if (units.data == NULL || ascii == NULL || !ta_identifier_string(*text, &units)) return false;
    size_t length = units.length / 2;
    for (size_t unit = 0; unit < length; ++unit) {
        uint32_t code = (uint32_t)units.data[2 * unit] | (uint32_t)units.data[2 * unit + 1] << 8;
        if (code >= 0x80) return false;
        ascii[unit] = (uint8_t)code;
    }
    *text = (ta_bytes){ascii, length};
    return true;
}

/* Whether the identifier at node names a binding in its dead zone here, which a read or a write of it
 * throws for (9.1.1.1.6 GetBindingValue and 9.1.1.1.5 SetMutableBinding of an uninitialized
 * binding): a parameter its own or an earlier parameter's default names; a let, const or class of
 * this function named directly before it has a local (const x = x; a captured one is a cell, which
 * checks itself); a class expression's own name in its heritage, before the class body (15.7.14
 * step 5.b: the class scope's binding is created, not yet initialized). */
bool ta_tree_dead_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    for (uint32_t i = 0; i < lowering->dead_reads.count; ++i)
        if (lowering->dead_reads.slots[i] == start) return true;
    if (lowering->early != NULL) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    uint32_t binding = reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
    if (binding == TA_RESOLVE_NONE || resolved->references[reference].function != lowering->function) return false;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    /* The class's own name, a cell when the heritage names it (ta_class_declaration); a function in
     * the heritage reads it when called, perhaps after the class is made. */
    if (entry->kind == TA_BIND_SELF && scope->kind == TA_SCOPE_CLASS) {
        if (scope->function != lowering->function) return false;
        uint32_t owner = ta_resolve_find((ta_resolve_table){resolved->classes, resolved->class_count, sizeof *resolved->classes}, scope->start);
        return owner != TA_RESOLVE_NONE && start < resolved->classes[owner].body;
    }
    return ta_tree_resolve(lowering, node).kind == TA_TREE_NAME_NONE && scope->kind != TA_SCOPE_MODULE && !entry->captured &&
        (entry->kind == TA_BIND_LET || entry->kind == TA_BIND_CONST || entry->kind == TA_BIND_CLASS);
}

/* What the identifier at node reads: a local, a module's binding or a global; 0 for what the token
 * compiler reads (a function as a value, a captured binding). */
uint32_t ta_tree_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_ir *ir = &lowering->ir;
    if (ta_tree_dead_name(lowering, node)) return ta_tree_dead_zone_throw(lowering, node);
    /* An enum member an initializer names, read from the enum's object (lower-tree-enum.c). */
    uint32_t member = lowering->enum_object != 0 ? ta_tree_enum_member_read(lowering, node) : 0;
    if (member != 0 || lowering->early != NULL) return member;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    uint32_t binding = reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
    ta_tree_name name = binding == TA_RESOLVE_NONE ? ta_tree_resolve(lowering, node) : ta_tree_binding_name(lowering, binding);
    /* In a standalone image a module function's slot is its value. A plain local read
     * of a stable alias can use that same constant. Keep cells and linked closures:
     * their reads check initialization or supply an environment. */
    if (name.kind == TA_TREE_NAME_LOCAL && !lowering->program->linked && binding != TA_RESOLVE_NONE &&
        resolved->bindings[binding].alias != TA_RESOLVE_NONE) {
        uint32_t definition = ta_callable_definition((ta_callable_source){lowering->program,
            lowering->place->source_index, resolved}, binding);
        if (definition != UINT32_MAX && !lowering->program->functions[definition].rebound)
            name = (ta_tree_name){.kind = TA_TREE_NAME_FUNCTION, .index = definition};
    }
    if (name.kind == TA_TREE_NAME_LOCAL || name.kind == TA_TREE_NAME_CELL)
        return ta_tree_name_read(lowering, &name);
    if (name.kind == TA_TREE_NAME_FUNCTION) {
        if (lowering->program->functions[name.index].arguments_main || !ta_address_definition(lowering->body, name.index))
            return 0;
        return ta_tree_definition_function(lowering, name.index, ta_tree_site(lowering, node));
    }
    if (name.kind != TA_TREE_NAME_NONE) return 0;
    if (reference == TA_RESOLVE_NONE) return 0;
    uint32_t site = ta_tree_site(lowering, node);
    ta_bytes text = ta_tree_text(lowering, node);
    /* A const or declare enum binds nothing: only its members are read (lower-tree-enum.c). */
    if (binding == TA_RESOLVE_NONE && ta_tree_enum_bare(lowering, node))
        return (void)ta_tree_early_error(lowering, node, "a const enum can only be read through its members"), 0;
    if (binding != TA_RESOLVE_NONE) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) return 0;
        /* A script's var of a session variable's name is the session variable. */
        if (ta_tree_session_var(lowering, binding)) return ta_tree_global_read(lowering, entry->name, site);
        /* A script's top-level binding is the realm's, read by its name (lower-tree-module.c). */
        ta_tree_name module_name = ta_tree_module_name(lowering, node);
        if (module_name.kind == TA_TREE_NAME_MODULE && !ta_module_name(lowering->program, lowering->place->source_index, entry->name))
            return ta_tree_name_read(lowering, &module_name);
        const ta_module_binding *module = ta_module_name(lowering->program, lowering->place->source_index, entry->name);
        /* A function declaration is read as its binding only when rebound (d-module-function-binding). */
        if (entry->kind == TA_BIND_FUNCTION && (module == NULL || !module->function)) return 0;
        return module ? ta_tree_module_read(ir, module, site) : 0;
    }
    /* An escaped identifier (\u0061sync) is read by its name's code points. */
    ta_arena *scratch = lowering->program->scratch;
    size_t used = scratch->used;
    uint32_t value = ta_tree_ascii_name(scratch, &text) ? ta_tree_unbound_value(lowering, &(ta_tree_unbound){text, site}) : 0;
    scratch->used = used;
    return value;
}

static uint32_t ta_tree_unbound_value(ta_tree_lowering *lowering, const ta_tree_unbound *name)
{
    ta_ir *ir = &lowering->ir;
    ta_bytes text = name->text;
    uint32_t site = name->site;
    /* A direct eval's arguments is its caller's arguments object: not passed yet, refused. */
    if (lowering->compilation->wrapped.direct && ta_equal(text, ta_text("arguments"))) return 0;
    if (ta_equal(text, ta_text("undefined")))
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (ta_equal(text, ta_text("NaN"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ta_binary64_nan()});
    if (ta_equal(text, ta_text("Infinity"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0 / 0.0});
    if (ta_callable(lowering->program, lowering->place->source_index, text) != UINT32_MAX ||
        ta_module_name(lowering->program, lowering->place->source_index, text)) return 0;
    return ta_tree_global_read(lowering, text, site);
}

/* A name read. The callee of a call is its call's (ta_tree_call). */
static bool ta_tree_identifier(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* A const enum's read the chain folded (lower-tree-enum.c): its value is the chain's already. */
    if (lowering->enum_skip_head == tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node) + 1) {
        lowering->enum_skip_head = 0;
        return true;
    }
    if (ta_tree_settled_call(lowering) || ta_tree_math_chain(lowering)) return true;
    uint32_t library = ta_tree_library_value(lowering, &frame->node);
    return ta_tree_push(lowering, library != 0 ? library : ta_tree_read(lowering, &frame->node));
}

/* A value as a tagged word: boxed unless it is one already; 0 when it never completes. */
static uint32_t ta_tree_tagged(ta_ir *ir, uint32_t value, uint32_t site)
{
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER) return 0;
    return type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
}

/* key in object: a number in an array asks the array; any other pair asks for the property, both
 * boxed. */
static uint32_t ta_tree_in(ta_ir *ir, const ta_tree_operation_input *input)
{
    uint32_t key = input->left, object = input->right;
    if (ir->nodes[key].type == TA_NUMBER && ir->nodes[object].type == TA_ARRAY)
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_HAS, .type = TA_BOOLEAN,
            .site = input->site, .arguments = {(uint32_t[]){key, object}, 2}});
    key = ta_tree_tagged(ir, key, input->site);
    object = ta_tree_tagged(ir, object, input->site);
    if (key == 0 || object == 0) return 0;
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = input->site, .arguments = {(uint32_t[]){key, object}, 2}});
}

/* Whether a node ends with a TypeScript assertion (x as T, x satisfies T): its last child past
 * trivia is the suffix, or ends with it. */
static bool ta_tree_ends_asserted(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage at = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at;
    while (tinyparse_tree_cursor_goto_last_child(cursor)) {
        while (ta_trivia_symbol(ta_symbol(syntax, cursor)))
            if (!tinyparse_tree_cursor_goto_previous_sibling(cursor)) return false;
        if (ta_symbol(syntax, cursor) == TA_GRAMMAR_assertion_suffix) return true;
    }
    return false;
}

/* Whether an assertion's type ends with a type's name (T, N.T): a < after it opens the name's
 * type arguments. Keywords, literals, arrays, typeof x and T<U> end otherwise. */
static bool ta_tree_ends_type_name(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *suffix)
{
    tinyparse_tree_cursor_storage at = *suffix;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at;
    while (tinyparse_tree_cursor_goto_last_child(cursor)) {
        while (ta_trivia_symbol(ta_symbol(syntax, cursor)))
            if (!tinyparse_tree_cursor_goto_previous_sibling(cursor)) return false;
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        if (symbol == TA_GRAMMAR_type_identifier || symbol == TA_GRAMMAR_nested_type_identifier) return true;
    }
    return false;
}

/* Operators a TypeScript assertion's type takes for its own, which TypeScript's parser then
 * rejects when the type cannot use them: & and | after a type are an intersection or a union
 * (x as T & -y: "Type expected"), and < or << after a type's name opens its type arguments
 * (x as T << 2: "Type parameter declaration expected"). Such a program is a syntax error, never
 * a bitwise, relational or shift operator. */
static bool ta_tree_operator_after_assertion(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    bool bitwise = frame->symbol == TA_GRAMMAR_bitwise_and_expression || frame->symbol == TA_GRAMMAR_bitwise_or_expression;
    if (!bitwise && frame->symbol != TA_GRAMMAR_relational_expression) return true;
    tinyparse_tree_cursor_storage child = frame->node, suffix = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    bool asserted = false, named = false;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (ta_trivia_symbol(symbol)) continue;
        if (ta_field(lowering->syntax, cursor) == TA_GRAMMAR_FIELD_operator) {
            if (bitwise && asserted)
                return ta_tree_early_error(lowering, &child, "a type expected after & or | in a TypeScript assertion's type");
            if (named && (symbol == TA_GRAMMAR_TOKEN_LESS || symbol == TA_GRAMMAR_TOKEN_LESS_LESS))
                return ta_tree_early_error(lowering, &child, "type arguments expected after a type's name in a TypeScript assertion");
            asserted = named = false;
        } else if (symbol == TA_GRAMMAR_assertion_suffix) {
            suffix = child;
            named = ta_tree_ends_type_name(lowering->syntax, &suffix);
        } else if (bitwise) asserted = ta_tree_ends_asserted(lowering->syntax, &child);
        else named = false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

enum { TA_TREE_STRING_JOIN_MAX = 8 };
_Static_assert(TA_INTRINSIC_STRING_JOIN_8 - TA_INTRINSIC_STRING_JOIN_2 + 2 == TA_TREE_STRING_JOIN_MAX,
               "fixed-arity string join intrinsics must match TA_TREE_STRING_JOIN_MAX");

typedef struct {
    const uint32_t *parts;
    const uint32_t *sites;
    uint32_t count, site;
    bool text;
} ta_tree_string_join;

static bool ta_tree_join_primitive(uint8_t type)
{
    return type == TA_STRING || type == TA_NUMBER || type == TA_BOOLEAN ||
        type == TA_NULL || type == TA_VOID || type == TA_BIGINT || type == TA_IR_NEVER;
}

/* Lowers 2..8 operands of a flattened string '+' chain (text == false, ToPrimitive(DEFAULT)) or
 * template literal (text == true, ToString) into one string_join_N call. Known primitives box
 * directly so numbers format on the stack without intermediate string handles; dynamic/object
 * operands run string_part_* inline as children so side effects and throws stay strictly left to right. */
static uint32_t ta_tree_string_join_chunk(ta_tree_lowering *lowering, const ta_tree_string_join *join)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arguments[TA_TREE_STRING_JOIN_MAX];
    uint32_t part_intrinsic = join->text ? TA_INTRINSIC_STRING_PART_TEXT : TA_INTRINSIC_STRING_PART_DEFAULT;
    for (uint32_t i = 0; i < join->count; ++i) {
        uint32_t part = join->parts[i];
        if (part == 0) return 0;
        uint8_t type = ir->nodes[part].type;
        if (!ta_tree_operand(type)) return 0;
        uint32_t site = join->sites ? join->sites[i] : join->site;
        uint32_t boxed = type == TA_DYNAMIC ? part : ta_ir_box(ir, part, site);
        if (boxed == 0) return 0;
        if (!ta_tree_join_primitive(type))
            boxed = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = part_intrinsic,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){boxed}, 1}});
        if (boxed == 0) return 0;
        arguments[i] = boxed;
    }
    uint32_t intrinsic = TA_INTRINSIC_STRING_JOIN_2 + (join->count - 2u);
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = intrinsic, .type = TA_STRING,
        .site = join->site, .arguments = {arguments, join->count}});
}

/* A binary operator's node: its operands left to right, folded at each operator child in order (the
 * grammar keeps a chain of one precedence flat: a + b - c is one node). */
static bool ta_tree_binary(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (!ta_tree_operator_after_assertion(lowering, frame)) return false;
    ta_ir_children values = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (values.count == 0 || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    /* One operand and no operator (a comment before the operand keeps the node): the operand. */
    tinyparse_tree_cursor_storage operator = frame->node;
    if (values.count == 1 && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator))
        return ta_tree_push(lowering, values.nodes[0]);
    uint32_t result = values.nodes[0], next = 1;
    do {
        if (ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_operator) continue;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_kw_instanceof) { /* lower-tree-class.c */
            if (next == values.count) return false;
            result = ta_tree_instanceof(lowering, &(ta_tree_operands){result, values.nodes[next++], ta_tree_site(lowering, &child)});
            if (result == 0) return false;
            continue;
        }
        if (symbol == TA_GRAMMAR_TOKEN_PLUS && lowering->ir.nodes[result].type == TA_STRING) {
            uint32_t site = ta_tree_site(lowering, &child);
            uint32_t parts[TA_TREE_STRING_JOIN_MAX], sites[TA_TREE_STRING_JOIN_MAX];
            uint32_t count = 1, op_site = site;
            bool joined = false;
            parts[0] = result;
            sites[0] = site;
            tinyparse_tree_cursor_storage lookahead = child;
            for (;;) {
                if (next == values.count) return false;
                uint32_t right = values.nodes[next++];
                if (count == TA_TREE_STRING_JOIN_MAX) {
                    result = ta_tree_string_join_chunk(lowering, &(ta_tree_string_join){parts, sites, count, site, false});
                    if (result == 0) return false;
                    parts[0] = result;
                    sites[0] = op_site;
                    count = 1;
                    joined = true;
                }
                parts[count] = right;
                sites[count++] = op_site;
                tinyparse_tree_cursor_storage probe = lookahead;
                bool more_plus = false;
                while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&probe)) {
                    if (ta_field(lowering->syntax, (const tinyparse_tree_cursor *)&probe) != TA_GRAMMAR_FIELD_operator) continue;
                    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&probe) == TA_GRAMMAR_TOKEN_PLUS) {
                        lookahead = probe;
                        op_site = ta_tree_site(lowering, &lookahead);
                        more_plus = true;
                    }
                    break;
                }
                if (!more_plus) break;
            }
            child = lookahead;
            if (!joined && count == 2u && lowering->ir.nodes[parts[1]].type == TA_STRING) {
                result = ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){
                    .intrinsic = TA_INTRINSIC_STRING_CONCAT, .type = TA_STRING, .site = site,
                    .arguments = {parts, 2}});
            } else {
                result = ta_tree_string_join_chunk(lowering, &(ta_tree_string_join){parts, sites, count, site, false});
            }
            if (result == 0) return false;
            continue;
        }
        size_t row = 0, rows = sizeof ta_binary_operators / sizeof ta_binary_operators[0];
        while (row < rows && ta_binary_operators[row].symbol != symbol) ++row;
        if (row == rows || next == values.count) return false;
        ta_tree_operation_input input = {ta_ir_source_operation(ta_binary_operators[row].opcode), result, values.nodes[next++], ta_tree_site(lowering, &child)};
        if (input.opcode == TA_IN_ARRAY) result = ta_tree_in(&lowering->ir, &input);
        else result = ta_tree_operation(lowering, &input);
        if (result == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return next == values.count && ta_tree_push(lowering, result);
}

/* Whether undefined at node names a binding (resolve.c records a reference for it only then). */
static bool ta_tree_bound_undefined(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    return reference != TA_RESOLVE_NONE && resolved->references[reference].binding != TA_RESOLVE_NONE;
}

/* The storage used by a write and the exact binding its source reference names. The binding
 * remains the same when name designates a cell's shadow slot rather than its primary slot. */
typedef struct {
    ta_tree_name name;
    uint32_t binding; /* TA_RESOLVE_NONE for a name with no resolved binding. */
} ta_tree_write_target;

/* A writable name at node, together with its binding identity. Immutable bindings are refused
 * except a script's const, whose realm write reports its TypeError. */
static bool ta_tree_writable(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_tree_write_target *target)
{
    *target = (ta_tree_write_target){.binding = TA_RESOLVE_NONE};
    ta_tree_name *name = &target->name;
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) == TA_GRAMMAR_kw_undefined &&
        !ta_tree_bound_undefined(lowering, node)) {
        /* undefined = v: the global's, which is not writable: its write throws a TypeError. */
        uint32_t key;
        if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal =
            (ta_literal){.kind = TA_WORD, .text = ta_text("undefined")}}, &key)) return false;
        *name = (ta_tree_name){TA_TREE_NAME_GLOBAL, TA_DYNAMIC, key, ta_tree_site(lowering, node)};
        return true;
    }
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier &&
        ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_kw_undefined) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference != TA_RESOLVE_NONE) target->binding = resolved->references[reference].binding;
    *name = ta_tree_resolve(lowering, node);
    if (name->kind == TA_TREE_NAME_NONE) *name = ta_tree_module_name(lowering, node);
    if (name->kind == TA_TREE_NAME_NONE) {
        *name = ta_tree_session_name(lowering, ta_tree_text(lowering, node));
        if (name->kind == TA_TREE_NAME_SESSION) return true;
        *name = ta_tree_global_name(lowering, node);
        return name->kind == TA_TREE_NAME_GLOBAL;
    }
    if (name->kind != TA_TREE_NAME_LOCAL && name->kind != TA_TREE_NAME_CELL && name->kind != TA_TREE_NAME_MODULE) return false;
    uint32_t binding = target->binding;
    if (binding == TA_RESOLVE_NONE) return false;
    uint8_t kind = resolved->bindings[binding].kind;
    /* A script's const is the realm's, whose write throws the TypeError itself. */
    if (kind == TA_BIND_CONST && ta_tree_script_binding(lowering, binding)) return true;
    return kind != TA_BIND_CONST && kind != TA_BIND_IMPORT && kind != TA_BIND_SELF;
}

/* Whether the value of the node being left is dropped: its consumer observes effects and exceptions
 * only (ta_tree_use). */
static bool ta_tree_discarded(const ta_tree_lowering *lowering)
{
    if (lowering->frame_count == 0) return false;
    return (*ta_tree_frame_at(lowering, lowering->frame_count - 1)).use == TA_TREE_USE_DISCARD;
}

/* A write of value to the local: its value kept, or dropped when the expression's is. A value of
 * another type than the local's is refused unless the local is dynamic (the pass boxes it). */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type);

/* The contract belongs to the resolved binding, independently of the storage selected for it. */
static uint32_t ta_tree_assert_write(ta_tree_lowering *lowering, const ta_tree_write_target *target, uint32_t value)
{
    const ta_tree_name *name = &target->name;
    if (name->kind == TA_TREE_NAME_MODULE) return ta_tree_assert_binding(lowering, target->binding, value);
    if (name->kind != TA_TREE_NAME_LOCAL && name->kind != TA_TREE_NAME_CELL) return value;
    return ta_tree_assert_binding(lowering, target->binding, value);
}

static bool ta_tree_write(ta_tree_lowering *lowering, const ta_tree_write_target *target, uint32_t value)
{
    const ta_tree_name *name = &target->name;
    ta_ir *ir = &lowering->ir;
    value = ta_tree_assert_write(lowering, target, value);
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    /* A captured binding is written through its cell (tagged), and the expression's value kept in a
     * temporary of its own type. */
    if (name->kind == TA_TREE_NAME_CELL || name->kind == TA_TREE_NAME_MODULE || name->kind == TA_TREE_NAME_SESSION ||
        name->kind == TA_TREE_NAME_GLOBAL) {
        if (!ta_tree_operand(type)) return false;
        if (ta_tree_discarded(lowering)) return ta_tree_push(lowering, ta_tree_name_write(lowering, name, value));
        uint32_t kept = ta_tree_temporary(lowering, type);
        if (kept == UINT32_MAX) return false;
        uint32_t write = ta_tree_name_write(lowering, name, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept,
            .variable = type, .value = value}));
        return write != 0 && ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = type,
            .body = {(uint32_t[]){write, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = type})}, 2}}));
    }
    /* A value the local cannot hold: lowered again with the local dynamic. A dynamic local takes any
     * value, an object, an array or a function boxed to its tagged handle. */
    if (type != name->type && !(name->type == TA_DYNAMIC && ta_tree_operand(type))) return ta_tree_widen(lowering, target->binding);
    if (type != name->type && !ta_tree_scalar(type) && (value = ta_ir_box(ir, value, ir->nodes[value].site)) == 0) return false;
    if (ta_tree_discarded(lowering))
        return ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = name->index, .variable = name->type, .value = value}));
    return ta_tree_push(lowering, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = name->index, .variable = name->type, .value = value}));
}

/* A frame local of the function no binding names: a temporary of the lowering. */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    return ta_tree_take_temporary(lowering, type);
}

/* A constant of the null, true and false keywords: null is the word 0 of its own type. */
static bool ta_tree_keyword(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    int32_t value = frame->symbol == TA_GRAMMAR_kw_true;
    uint8_t type = frame->symbol == TA_GRAMMAR_kw_null ? TA_NULL : TA_BOOLEAN;
    return ta_tree_push(lowering, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = value, .type = type}));
}

/* Two arms' common type: their own when they agree, the other's when one never completes (a
 * throw), else the tagged value both box to: an object, a function, an array or a call with no
 * value (undefined) as well as a primitive. */
static uint8_t ta_tree_join(const ta_ir *ir, uint32_t first, uint32_t second)
{
    uint8_t one = ir->nodes[first].type, other = ir->nodes[second].type;
    if (one == other) return one;
    if (one == TA_IR_NEVER) return other;
    if (other == TA_IR_NEVER) return one;
    return ta_tree_operand(one) && ta_tree_operand(other) ? TA_DYNAMIC : 0;
}

/* The arms of a value's if: the one value each, joined to type. */
typedef struct {
    uint32_t condition, consequent, alternative, site;
} ta_tree_choice;

static uint32_t ta_tree_choose(ta_ir *ir, const ta_tree_choice *choice)
{
    if (choice->condition == 0 || choice->consequent == 0 || choice->alternative == 0) return 0;
    uint8_t type = ta_tree_join(ir, choice->consequent, choice->alternative);
    if (type == 0 || type == TA_IR_NEVER) return 0;
    /* Arms of two types are each boxed; two calls with no value make an if with none
     * (c ? f() : g() as a statement). */
    uint32_t consequent = choice->consequent, alternative = choice->alternative;
    if (type == TA_DYNAMIC) {
        consequent = ta_ir_box(ir, consequent, choice->site);
        alternative = ta_ir_box(ir, alternative, choice->site);
        if (consequent == 0 || alternative == 0) return 0;
    }
    return ta_ir_if(ir, (ta_ir_if_fields){.type = type, .site = choice->site, .condition = choice->condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){consequent}, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){alternative}, 1}})});
}

/* One step of a value-used logical chain: left && right, left || right or left ?? right, by the
 * operator's symbol. The left value is kept while it is tested, unless it is a boolean whose short
 * circuit is a constant; the right is evaluated only in its arm. This is the exact operand-result
 * path: both arms keep their JavaScript values, boxed only when their types differ. */
typedef struct {
    ta_grammar_symbol symbol;
    uint32_t left, right, site;
} ta_tree_logical_input;

static uint32_t ta_tree_logical(ta_tree_lowering *lowering, const ta_tree_logical_input *input)
{
    ta_ir *ir = &lowering->ir;
    uint32_t left = input->left, right = input->right;
    if (left == 0 || right == 0) return 0;
    uint8_t type = ir->nodes[left].type;
    if (type == TA_IR_NEVER) return left; /* A left that never completes: the right is never evaluated. */
    if (!ta_tree_operand(type)) return 0;
    /* Any other kind (null, undefined, an object, a function, an array, a symbol, a bigint) is
     * tested as the tagged value it boxes to. */
    if (type != TA_NUMBER && type != TA_STRING && type != TA_BOOLEAN && type != TA_DYNAMIC) {
        if ((left = ta_ir_box(ir, left, input->site)) == 0) return 0;
        type = TA_DYNAMIC;
    }
    ta_tree_kept kept;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION) {
        /* A number, a string or a boolean is never nullish. */
        if (type != TA_DYNAMIC) return left;
        uint8_t right_kind = ir->nodes[right].kind;
        if (right_kind == TA_IR_I32_CONST || right_kind == TA_IR_I64_CONST || right_kind == TA_IR_F64_CONST ||
            right_kind == TA_IR_LOCAL_GET)
            return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_DEFAULT,
                .type = TA_DYNAMIC, .site = input->site, .arguments = {(uint32_t[]){left, ta_ir_box(ir, right, input->site)}, 2}});
        uint32_t test = ta_tree_nullish(ir, ta_tree_keep(lowering, left, &kept), &kept);
        if (test == 0) return 0;
        return ta_tree_choose(ir, &(ta_tree_choice){test, right, ta_tree_kept_value(ir, &kept), input->site});
    }
    /* A boolean's short circuit is the boolean itself: && yields false on its false edge and ||
     * yields true on its true edge, so the left value needs no temporary. Any other type returns
     * the left value itself when it short-circuits (0, NaN, '', null, ...), so it is kept. */
    if (type == TA_BOOLEAN) {
        uint32_t edge = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
            .i32 = input->symbol == TA_GRAMMAR_TOKEN_BAR_BAR ? 1 : 0, .type = TA_BOOLEAN, .site = input->site});
        if (input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND)
            return ta_tree_choose(ir, &(ta_tree_choice){left, right, edge, input->site});
        return ta_tree_choose(ir, &(ta_tree_choice){left, edge, right, input->site});
    }
    uint32_t keep = ta_tree_keep(lowering, left, &kept);
    if (keep == 0) return 0;
    uint32_t test = ta_tree_truth(lowering, keep, input->site);
    if (input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND)
        return ta_tree_choose(ir, &(ta_tree_choice){test, right, ta_tree_kept_value(ir, &kept), input->site});
    return ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), right, input->site});
}

/* Checks a logical chain's operands and operator: ?? next to && or || unparenthesized is an early
 * error (ECMA-262, 13.13), and a chain node has one operator. */
static bool ta_tree_logical_check(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_grammar_symbol *operator)
{
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    *operator = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do {
        ta_grammar_symbol operand = ta_symbol(lowering->syntax, cursor);
        if (ta_trivia_symbol(operand)) continue;
        if ((frame->symbol == TA_GRAMMAR_nullish_expression) ?
            (operand == TA_GRAMMAR_logical_and_expression || operand == TA_GRAMMAR_logical_or_expression) :
            operand == TA_GRAMMAR_nullish_expression) {
            if (ta_tree_has_operator(lowering, &child))
                return ta_tree_early_error(lowering, &child, "?? mixed with && or || needs parentheses");
        }
        if (ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_operator) continue;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (*operator == 0) *operator = symbol;
        else if (*operator != symbol) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return *operator != 0;
}

/* A logical chain used as a condition or for its effects: its operands, operator, site, and
 * whether the consumer asks for truth or only effects. */
typedef struct {
    ta_ir_children values;
    ta_grammar_symbol symbol;
    uint32_t site;
    bool condition;
} ta_tree_logical_use;

/* The leaf value of a short-circuit chain by use: truth for a condition, effects only otherwise. */
static uint32_t ta_tree_logical_operand(ta_tree_lowering *lowering, uint32_t value, const ta_tree_logical_use *use)
{
    if (lowering->ir.nodes[value].type == TA_IR_NEVER) return value;
    return use->condition ? ta_tree_truth(lowering, value, use->site) :
        ta_tree_discard_value(&lowering->ir, value);
}

/* A ?? chain used as a condition or for its effects: each left operand is evaluated once for its
 * nullish test, the right continues only when it is nullish. */
static uint32_t ta_tree_logical_short_nullish(ta_tree_lowering *lowering, const ta_tree_logical_use *use)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = use->values;
    uint32_t site = use->site;
    uint32_t tail = ta_tree_logical_operand(lowering, values.nodes[values.count - 1], use);
    if (tail == 0) return 0;
    for (uint32_t i = values.count - 1; i-- > 0;) {
        uint32_t operand = values.nodes[i];
        uint8_t type = ir->nodes[operand].type;
        if (type == TA_IR_NEVER) {
            tail = operand;
            continue;
        }
        if (type == TA_NULL || type == TA_VOID) {
            uint32_t left = type == TA_VOID ? operand : ta_tree_discard_value(ir, operand);
            if (left == 0) return 0;
            tail = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[tail].type, .site = site,
                .body = {(uint32_t[]){left, tail}, 2}});
            if (tail == 0) return 0;
            continue;
        }
        if (type != TA_DYNAMIC) {
            tail = ta_tree_logical_operand(lowering, operand, use);
            if (tail == 0) return 0;
            continue;
        }
        ta_tree_kept kept;
        uint32_t keep = ta_tree_keep(lowering, operand, &kept);
        if (keep == 0) return 0;
        uint32_t test = ta_tree_nullish(ir, keep, &kept);
        if (test == 0) return 0;
        if (use->condition) {
            uint32_t truth = ta_tree_truth(lowering, ta_tree_kept_value(ir, &kept), site);
            if (truth == 0) return 0;
            tail = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .site = site, .condition = test,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&tail, 1}}),
                .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&truth, 1}})});
        } else {
            tail = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = test,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&tail, 1}})});
        }
        if (tail == 0) return 0;
    }
    return tail;
}

/* A && or || chain used as a condition or for its effects: short-circuit control flow over truth
 * tests, with a boolean result or none and no operand value merge or boxing. */
static uint32_t ta_tree_logical_short(ta_tree_lowering *lowering, const ta_tree_logical_use *use)
{
    ta_ir *ir = &lowering->ir;
    ta_grammar_symbol symbol = use->symbol;
    if (symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION) return ta_tree_logical_short_nullish(lowering, use);
    if (symbol != TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND && symbol != TA_GRAMMAR_TOKEN_BAR_BAR) return 0;
    ta_ir_children values = use->values;
    uint32_t site = use->site;
    uint32_t tail = ta_tree_logical_operand(lowering, values.nodes[values.count - 1], use);
    if (tail == 0) return 0;
    for (uint32_t i = values.count - 1; i-- > 0;) {
        uint32_t operand = values.nodes[i];
        if (ir->nodes[operand].type == TA_IR_NEVER) {
            tail = operand;
            continue;
        }
        uint32_t test = ta_tree_truth(lowering, operand, site);
        if (test == 0) return 0;
        if (use->condition) {
            uint32_t edge = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = symbol == TA_GRAMMAR_TOKEN_BAR_BAR ? 1 : 0,
                .type = TA_BOOLEAN, .site = site});
            uint32_t consequent = symbol == TA_GRAMMAR_TOKEN_BAR_BAR ? edge : tail;
            uint32_t alternative = symbol == TA_GRAMMAR_TOKEN_BAR_BAR ? tail : edge;
            tail = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .site = site, .condition = test,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&consequent, 1}}),
                .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&alternative, 1}})});
        } else {
            if (symbol == TA_GRAMMAR_TOKEN_BAR_BAR) {
                test = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN,
                    .site = site, .operand = test});
                if (test == 0) return 0;
            }
            tail = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = test,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&tail, 1}})});
        }
        if (tail == 0) return 0;
    }
    return tail;
}

/* A logical chain of one operator: the grammar keeps a && b && c flat, as the binary operators. */
static bool ta_tree_logical_chain(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    /* One operand and no operator (a comment before the operand keeps the node): the operand. */
    if (values.count == 1 && !ta_tree_has_operator(lowering, &frame->node)) return ta_tree_push(lowering, values.nodes[0]);
    if (values.count < 2) return false;
    ta_grammar_symbol symbol;
    if (!ta_tree_logical_check(lowering, frame, &symbol)) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (frame->use == TA_TREE_USE_CONDITION || frame->use == TA_TREE_USE_DISCARD) {
        ta_tree_logical_use use = {.values = values, .symbol = symbol, .site = site,
            .condition = frame->use == TA_TREE_USE_CONDITION};
        uint32_t result = ta_tree_logical_short(lowering, &use);
        return result != 0 && ta_tree_push(lowering, result);
    }
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t result = values.nodes[0], next = 1;
    do {
        if (ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_operator) continue;
        if (next == values.count) return false;
        result = ta_tree_logical(lowering, &(ta_tree_logical_input){symbol, result, values.nodes[next++],
            ta_tree_site(lowering, &child)});
        if (result == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return next == values.count && ta_tree_push(lowering, result);
}

/* condition ? consequence : alternative. A condition use tests both arms as booleans; a discarded
 * use evaluates only the chosen arm for effects. The value use keeps each arm's exact result. */
static bool ta_tree_conditional(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != 3) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t test = ta_tree_truth_result(lowering, values.nodes[0], site);
    if (test == 0) return false;
    if (frame->use == TA_TREE_USE_CONDITION || frame->use == TA_TREE_USE_DISCARD) {
        bool condition = frame->use == TA_TREE_USE_CONDITION;
        uint32_t consequent = condition ? ta_tree_truth_result(lowering, values.nodes[1], site) :
            ta_tree_discard_value(ir, values.nodes[1]);
        uint32_t alternative = condition ? ta_tree_truth_result(lowering, values.nodes[2], site) :
            ta_tree_discard_value(ir, values.nodes[2]);
        if (consequent == 0 || alternative == 0) return false;
        uint8_t type = TA_BOOLEAN;
        if (!condition)
            type = ir->nodes[test].type == TA_IR_NEVER ||
                (ir->nodes[consequent].type == TA_IR_NEVER && ir->nodes[alternative].type == TA_IR_NEVER) ?
                TA_IR_NEVER : TA_VOID;
        return ta_tree_push(lowering, ta_ir_if(ir, (ta_ir_if_fields){.type = type, .site = site, .condition = test,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&consequent, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&alternative, 1}})}));
    }
    return ta_tree_push(lowering, ta_tree_choose(ir, &(ta_tree_choice){test, values.nodes[1], values.nodes[2], site}));
}

/* The comma operator: each value but the last dropped. */
static bool ta_tree_comma(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count == 0) return false;
    uint32_t last = values.nodes[values.count - 1];
    if (frame->use == TA_TREE_USE_DISCARD) {
        uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[last].type == TA_IR_NEVER ?
            TA_IR_NEVER : TA_VOID});
        for (uint32_t index = 0; index < values.count; ++index) {
            uint32_t discarded = ta_tree_discard_value(ir, values.nodes[index]);
            if (discarded == 0) return false;
            ta_ir_attach(ir, sequence, discarded);
        }
        return !ir->failed && ta_tree_push(lowering, sequence);
    }
    /* The last operand is the value: a call of a function that returns nothing is undefined, as
     * its value is anywhere else. Minified code chains any number of operands. A condition use
     * leaves a void result to its truth test instead of boxing undefined. */
    if (frame->use != TA_TREE_USE_CONDITION && ir->nodes[last].type == TA_VOID)
        last = ta_ir_box(ir, last, ta_tree_site(lowering, &frame->node));
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[last].type});
    for (uint32_t index = 0; index + 1 < values.count; ++index) {
        uint32_t discarded = ta_tree_discard_value(ir, values.nodes[index]);
        if (discarded == 0) return false;
        ta_ir_attach(ir, sequence, discarded);
    }
    ta_ir_attach(ir, sequence, last);
    return !ir->failed && ta_tree_push(lowering, sequence);
}

/* typeof of a name no binding declares (13.5.1.2 step 2 and 3): "undefined" when the global object
 * has no such property, else the type of its value; never a ReferenceError. A built-in the realm
 * starts with is read as any global; in a program with scripts the script environment is asked
 * (OPTIONAL); a planned global is "undefined" unless the program defined it (d-planned-globals);
 * a session global is read as itself. 0 when the name is not such a global. */
static uint32_t ta_tree_typeof_name(ta_tree_lowering *lowering, const ta_tree_unbound *global);

static uint32_t ta_tree_typeof_global(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding != TA_RESOLVE_NONE) return 0;
    /* An escaped name (typeof \u0061bc) is its name's code points. */
    ta_bytes name = ta_tree_text(lowering, node);
    ta_arena *scratch = lowering->program->scratch;
    size_t used = scratch->used;
    uint32_t value = ta_tree_ascii_name(scratch, &name) ?
        ta_tree_typeof_name(lowering, &(ta_tree_unbound){name, ta_tree_site(lowering, node)}) : 0;
    scratch->used = used;
    return value;
}

static uint32_t ta_tree_typeof_name(ta_tree_lowering *lowering, const ta_tree_unbound *global)
{
    ta_bytes name = global->text;
    ta_binding session;
    /* A function's arguments object, or an arrow's, is no global (ta_tree_resolve reads it). */
    if ((lowering->arguments || lowering->arguments_cell) && ta_equal(name, ta_text("arguments"))) return 0;
    if (ta_session_binding(lowering->place, name, &session) ||
        ta_callable(lowering->program, lowering->place->source_index, name) != UINT32_MAX ||
        ta_module_name(lowering->program, lowering->place->source_index, name)) return 0;
    for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_native_method_at(ta_initial_globals[i])->name))) return 0;
    if (ta_equal(name, ta_text("undefined")) || ta_equal(name, ta_text("NaN")) || ta_equal(name, ta_text("Infinity")) ||
        ta_equal(name, ta_text("Number")) || ta_equal(name, ta_text("BigInt")) || ta_equal(name, ta_text("String")) ||
        ta_equal(name, ta_text("Object"))) return 0;
    if (lowering->program->builtins) { /* No built-in's source reads the global object (d-bc-builtins). */
        ta_error(lowering->place, "a built-in's source reads a global that is not one of the realm's own built-ins");
        return 0;
    }
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = name}}, &key)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t site = global->site;
    /* A program with scripts: the realm's script environment first, its lexical bindings too
     * (script_environment OPTIONAL: undefined for a name it lacks, a ReferenceError in a TDZ). */
    if (lowering->program->script_entries || lowering->compilation->wrapped.body_close)
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING,
            .site = site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_SCRIPT_ENVIRONMENT, .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
            ta_tree_word(ir, (int32_t)key), ta_tree_word(ir, TA_ENV_OPTIONAL)}, 2}})}, 1}});
    uint32_t has = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
        ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site})}, 2}});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_READ_FIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site}), ta_tree_word(ir, (int32_t)key)}, 2}});
    uint32_t value = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .site = site, .condition = has,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){read}, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){ta_tree_undefined(ir)}, 1}})});
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING,
        .site = site, .arguments = {(uint32_t[]){value}, 1}});
}

static bool ta_tree_tail_first(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor);
static bool ta_tree_tail_next(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor);

/* delete super.name and delete super[key] (13.5.1.2): this read, which throws in a derived
 * constructor before super() (GetThisBinding), the key evaluated but not converted, then a
 * ReferenceError: a super reference cannot be deleted. 0 for any other chain on super. */
static uint32_t ta_tree_delete_super(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage tail = *chain, only = {0}, key;
    uint32_t tails = 0, site = ta_tree_site(lowering, chain), message;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return 0;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        only = tail;
        ++tails;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    const ta_lexical *lexical = lowering->body->lexical;
    /* A method's, or an arrow's in one, which reaches the method's home object through its cell. */
    if (tails != 1 || lexical == NULL || (!lexical->home && lowering->home_cell == 0)) return 0;
    tinyparse_tree_cursor_storage first = only;
    if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return 0;
    ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
    if (opening != TA_GRAMMAR_TOKEN_DOT && opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET) return 0;
    uint32_t this_value = ta_tree_class_this(lowering), statements[3], count = 0;
    if (this_value == 0) return 0;
    statements[count++] = ta_ir_drop(ir, (ta_ir_drop_fields){.value = this_value});
    key = only;
    if (opening == TA_GRAMMAR_TOKEN_LEFT_BRACKET) {
        uint32_t height = lowering->value_count;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &key) || !ta_tree_lower(lowering, &key) ||
            lowering->value_count != height + 1) return 0;
        uint32_t value = lowering->values[--lowering->value_count];
        if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return 0;
        statements[count++] = ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
    }
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
        .text = ta_text("Unsupported reference to 'super'")}}, &message)) return 0;
    lowering->program->exception_tag = true;
    statements[count++] = ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR,
        .message = (int32_t)message, .site = site});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {statements, count}});
}

/* Whether a chain's last tail is a member, .name or [key] (after ?. too), not a call. */
static bool ta_tree_member_last(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain)
{
    tinyparse_tree_cursor_storage tail = *chain;
    bool member = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = tail;
        if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return false;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening == TA_GRAMMAR_TOKEN_QUESTION_DOT) {
            if (!ta_tree_tail_next(lowering, (tinyparse_tree_cursor *)&first)) return false;
            opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
            if (opening == TA_GRAMMAR_identifier_name || opening == TA_GRAMMAR_private_property_identifier) opening = TA_GRAMMAR_TOKEN_DOT;
        }
        member = opening == TA_GRAMMAR_TOKEN_DOT || opening == TA_GRAMMAR_TOKEN_LEFT_BRACKET;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    return member;
}

/* delete a?.b and delete a?.b.c (13.5.1.2 with 13.3.9.1): the chain lowered as a target, deleted
 * inside its block (ta_tree_chain_leave); a short circuit leaves undefined, which deletes nothing
 * and is true. 0 for a chain with no optional tail, or one whose last tail is a call. */
static uint32_t ta_tree_delete_optional(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage tail = *chain;
    bool optional = false, member = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return 0;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = tail;
        if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return 0;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening == TA_GRAMMAR_TOKEN_QUESTION_DOT) {
            optional = true;
            if (!ta_tree_tail_next(lowering, (tinyparse_tree_cursor *)&first)) return 0;
            opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
            if (opening == TA_GRAMMAR_identifier_name || opening == TA_GRAMMAR_private_property_identifier) opening = TA_GRAMMAR_TOKEN_DOT;
        }
        member = opening == TA_GRAMMAR_TOKEN_DOT || opening == TA_GRAMMAR_TOKEN_LEFT_BRACKET;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    if (!optional || !member) return 0;
    uint32_t height = lowering->value_count, saved_end = lowering->reference_end, saved_frame = lowering->reference_frame;
    lowering->reference_end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)chain);
    lowering->reference_frame = lowering->frame_count;
    lowering->reference_use = TA_TREE_REFERENCE_DELETE;
    bool lowered = ta_tree_lower(lowering, chain);
    lowering->reference_use = 0;
    lowering->reference_end = saved_end;
    lowering->reference_frame = saved_frame;
    if (!lowered || lowering->value_count != height + 1) return 0;
    uint32_t value = lowering->values[--lowering->value_count];
    if (value == 0 || ir->nodes[value].type != TA_DYNAMIC) return 0;
    uint32_t refused = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN}), 0);
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_NE, .type = TA_BOOLEAN, .left = value, .right = refused});
}

/* delete (13.5.1.2): of a member, its object and key evaluated and the property deleted
 * (property_delete, strict: a property that cannot be deleted throws); of any other expression but a
 * name, the expression evaluated and true. delete of a name is refused: a SyntaxError in strict code. */
/* Whether a chain's last tail reads a private name, o.#x or o?.#x. */
static bool ta_tree_private_tail(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *chain)
{
    tinyparse_tree_cursor_storage tail = *chain, last = {0};
    bool found = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        last = tail;
        found = true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    return found && ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &last) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&last) == TA_GRAMMAR_private_property_identifier;
}

static uint32_t ta_tree_delete(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *operand)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, operand);
    tinyparse_tree_cursor_storage argument[1] = {*operand};
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)argument);
    /* delete (o.p) deletes o.p: the parentheses around a name or a member are looked through. */
    while (symbol == TA_GRAMMAR_parenthesized_expression) {
        tinyparse_tree_cursor_storage inner = *argument;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner)) return 0;
        while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&inner)) return 0;
        ta_grammar_symbol within = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner);
        if (within != TA_GRAMMAR_identifier && within != TA_GRAMMAR_kw_undefined && within != TA_GRAMMAR_member_or_call &&
            within != TA_GRAMMAR_parenthesized_expression) break;
        *argument = inner;
        symbol = within;
    }
    /* Early errors (13.5.1.1): a name, and a private member, in strict code. */
    if (symbol == TA_GRAMMAR_identifier || symbol == TA_GRAMMAR_kw_undefined) /* undefined: a keyword to the grammar. */
        return (void)ta_tree_early_error(lowering, argument, "delete of an unqualified name in strict code"), 0;
    if (symbol == TA_GRAMMAR_member_or_call && ta_tree_private_tail(lowering, argument))
        return (void)ta_tree_early_error(lowering, argument, "a private member cannot be deleted"), 0;
    tinyparse_tree_cursor_storage head = *argument;
    if (symbol == TA_GRAMMAR_member_or_call && ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_kw_super)
        return ta_tree_delete_super(lowering, argument);
    ta_tree_reference member;
    if (symbol == TA_GRAMMAR_member_or_call && ta_tree_member_reference(lowering, argument, &member)) {
        uint32_t sides[3] = {member.object, member.key, ta_tree_word(ir, 1)};
        for (unsigned i = 0; i < 2; ++i) {
            uint8_t type = ir->nodes[sides[i]].type;
            if (!ta_tree_operand(type) || (type != TA_DYNAMIC && (sides[i] = ta_ir_box(ir, sides[i], site)) == 0)) return 0;
        }
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_DELETE, .type = TA_BOOLEAN,
            .site = site, .arguments = {sides, 3}});
    }
    /* delete a?.b deletes; delete f() and delete a?.f() evaluate the call and are true (13.5.1.2 step 2). */
    if (symbol == TA_GRAMMAR_member_or_call && ta_tree_member_last(lowering, argument))
        return ta_tree_delete_optional(lowering, argument);
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, argument) || lowering->value_count != height + 1) return 0;
    uint32_t value = lowering->values[--lowering->value_count];
    if (value == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){
        ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}), ta_tree_word(ir, 1)}, 2}});
}

/* A prefix operator: its argument walked. typeof of a global no binding declares is made here
 * (ta_tree_typeof_global), its frame's state[1] set so the leave keeps it. */
static bool ta_tree_unary_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage operator = frame->node, argument = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument)) return false;
    frame->state[0] = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    if (frame->state[0] == TA_GRAMMAR_kw_delete) {
        frame->state[1] = 1;
        frame->visit = TA_TREE_NONE;
        uint32_t deleted = ta_tree_delete(lowering, &argument);
        return deleted != 0 && ta_tree_push(lowering, deleted);
    }
    /* typeof (x) is typeof x: parentheses keep the reference (13.2.9.1). */
    while (frame->state[0] == TA_GRAMMAR_kw_typeof &&
           ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&argument) == TA_GRAMMAR_parenthesized_expression) {
        tinyparse_tree_cursor_storage inner = argument;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&inner;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) break;
        while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_identifier &&
               ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_parenthesized_expression)
            if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || !tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
        ta_grammar_symbol within = ta_symbol(lowering->syntax, cursor);
        if (within != TA_GRAMMAR_identifier && within != TA_GRAMMAR_parenthesized_expression) break;
        argument = inner;
    }
    if (frame->state[0] == TA_GRAMMAR_kw_typeof &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&argument) == TA_GRAMMAR_identifier) {
        uint32_t global = ta_tree_typeof_global(lowering, &argument);
        if (global != 0) {
            frame->state[1] = 1;
            frame->visit = TA_TREE_NONE;
            return ta_tree_push(lowering, global);
        }
    }
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_argument;
    return true;
}

static uint32_t ta_tree_unary(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    uint8_t type = ir->nodes[value].type;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    switch (frame->state[0]) {
    case TA_GRAMMAR_kw_await: {
        const ta_function *source = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
        if (!(lowering->body->generator != 0 && source->async)) {
            tinyparse_tree_cursor_storage op_node = frame->node;
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&op_node)) return 0;
            uint32_t callee = ta_tree_read(lowering, &op_node), arg = ta_tree_tagged(ir, value, site);
            uint32_t arity = lowering->program->arity;
            if (callee == 0 || arg == 0 || arity < 1 || arity + 3 > TA_MAX_OPERANDS) return 0;
            uint32_t arguments[TA_MAX_OPERANDS + 3];
            arguments[0] = ta_tree_undefined(ir);
            arguments[1] = ta_tree_tagged(ir, callee, site);
            arguments[2] = arg;
            return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
                .site = site, .arguments = {arguments, 3}});
        }
        return ta_tree_await(lowering, value, site);
    }
    case TA_GRAMMAR_TOKEN_EXCLAMATION:
        return ta_tree_negated(ir, ta_tree_truth(lowering, value, site), true);
    case TA_GRAMMAR_kw_void: {
        uint32_t discarded = ta_tree_discard_value(ir, value);
        return discarded != 0 ? ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){
            discarded, ta_tree_undefined(ir)}, 2}}) : 0;
    }
    case TA_GRAMMAR_kw_typeof: {
        if (type == TA_DYNAMIC)
            return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING,
                .site = site, .arguments = {(uint32_t[]){value}, 1}});
        unsigned name = ta_type_name(type);
        if (name == TA_NAME_COUNT || type == TA_VOID) return 0;
        uint32_t text = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_NAME_REFERENCE + (int32_t)name, .type = TA_STRING});
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_STRING, .body = {(uint32_t[]){
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}), text}, 2}});
    }
    default: break;
    }
    /* Any other operand (a BigInt, an object of a known kind) is boxed, as for a binary operator. */
    if (!ta_tree_scalar(type)) {
        if (!ta_tree_operand(type) || (value = ta_ir_box(ir, value, site)) == 0) return 0;
        type = TA_DYNAMIC;
    }
    switch (frame->state[0]) {
    case TA_GRAMMAR_unary_minus:
        if (type == TA_NUMBER) return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_NEG, .type = TA_NUMBER, .operand = value});
        value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NEGATE, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){value}, 1}});
        return type == TA_DYNAMIC ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    case TA_GRAMMAR_unary_plus:
        if (type == TA_NUMBER) return value;
        if (type == TA_BOOLEAN || type == TA_NULL)
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = value});
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = type == TA_STRING ?
            TA_INTRINSIC_STRING_TO_NUMBER : TA_INTRINSIC_VALUE_NUMERIC_PLUS, .type = TA_NUMBER, .site = site,
            .arguments = {(uint32_t[]){value}, 1}});
    case TA_GRAMMAR_TOKEN_TILDE:
        if (type == TA_NUMBER) {
            uint32_t word = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_XOR, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){value}, 1}}), .right = ta_tree_word(ir, -1)});
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
        }
        value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_BIT_NOT, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){value}, 1}});
        return type == TA_DYNAMIC ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    default: return 0;
    }
}

static bool ta_tree_unary_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count == 1 && frame->state[1] != 0) return ta_tree_push(lowering, values.nodes[0]);
    return values.count == 1 && ta_tree_push(lowering, ta_tree_unary(lowering, frame, values.nodes[0]));
}

/* A destructuring assignment (13.15.5): the pattern bound to the value (lower-tree-pattern.c); the
 * expression's value is the right side's, kept in a temporary unless it is dropped. */
static bool ta_tree_destructure(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *left, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER) return false;
    ta_tree_bind_request request = {.target = *left, .value = value, .kind = TA_TREE_BIND_ASSIGN};
    if (ta_tree_discarded(lowering)) return ta_tree_bind(lowering, &request);
    if (type == TA_VOID) value = ta_ir_box(ir, value, ta_tree_site(lowering, left));
    uint32_t kept = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (kept == UINT32_MAX) return false;
    uint32_t keep = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept, .variable = TA_DYNAMIC, .value = value});
    request.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC});
    if (!ta_tree_bind(lowering, &request)) return false;
    uint32_t bound = lowering->values[--lowering->value_count];
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
        .body = {(uint32_t[]){keep, bound, result}, 3}}));
}

/* An assignment frame's state[1]: what the left side is. */
/* An assignment's or an update's target with the parentheses and TypeScript's assertions around it
 * looked through: (x), ((o.p)), (x as T), <T>x, x!. */
static bool ta_tree_unwrap_target(const ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *target)
{
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)target);
        tinyparse_tree_cursor_storage inner = *target, operator = *target;
        if (symbol == TA_GRAMMAR_parenthesized_expression) {
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner)) return false;
            while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
                if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&inner)) return false;
        } else if (symbol == TA_GRAMMAR_relational_expression && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) {
            if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &inner)) return false; /* x as T */
        } else if (symbol == TA_GRAMMAR_type_assertion) {
            if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_expression, &inner)) return false; /* <T>x */
        } else if (symbol == TA_GRAMMAR_member_or_call) {
            if (!ta_tree_bang_only(lowering->syntax, target, &inner)) return true; /* x!, x!! */
        } else return true;
        *target = inner;
    }
}

static bool ta_tree_tail_first(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor);

/* A simple assignment target (13.15.1, 13.4.1), unwrapped: a name but eval and arguments (undefined
 * included: its write throws at run time), or a member access. Anything else (this, new.target, a
 * call, an optional chain, a literal, a parenthesized pattern) is an early error, reported. */
static bool ta_tree_simple_target(ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *target)
{
    if (!ta_tree_unwrap_target(lowering, target)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)target);
    if (symbol == TA_GRAMMAR_kw_undefined) return true;
    if (symbol == TA_GRAMMAR_identifier) {
        if (ta_tree_name_is(lowering, target, ta_text("eval")) || ta_tree_name_is(lowering, target, ta_text("arguments")))
            return ta_tree_early_error(lowering, target, "eval or arguments assigned in strict code");
        return true;
    }
    if (symbol != TA_GRAMMAR_member_or_call) return ta_tree_early_error(lowering, target, "invalid assignment target");
    tinyparse_tree_cursor_storage tail = *target;
    bool callable = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = tail;
        if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return false;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening == TA_GRAMMAR_TOKEN_QUESTION_DOT)
            return ta_tree_early_error(lowering, target, "optional chain as an assignment target");
        callable = opening != TA_GRAMMAR_TOKEN_DOT && opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET && opening != TA_GRAMMAR_non_null_bang;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    return !callable || ta_tree_early_error(lowering, target, "call as an assignment target");
}

/* TA_TREE_TARGET_NONE: no assignment at all, the node the parser keeps around an expression a comment
 * precedes (x = /\* c *\/ 1 has right: assignment_expression of the comment and left: 1); its value is
 * the expression's. */
enum { TA_TREE_TARGET_LOCAL = 0, TA_TREE_TARGET_MEMBER = 1, TA_TREE_TARGET_PATTERN = 2, TA_TREE_TARGET_NONE = 3,
    TA_TREE_TARGET_SELF = 4, TA_TREE_TARGET_IMPORT = 5, TA_TREE_TARGET_CONST = 6, TA_TREE_TARGET_CONST_LOGICAL = 7,
    TA_TREE_TARGET_DEAD = 8 };

/* Whether the name at node is a function expression's own name (its SELF binding), which strict code
 * never assigns: the assignment throws a TypeError (15.2.5 CreateImmutableBinding, 9.1.1.1.5). */
static bool ta_tree_self_name(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding == TA_RESOLVE_NONE) return false;
    return resolved->bindings[resolved->references[reference].binding].kind == TA_BIND_SELF;
}

/* An assignment: the target settled on entering (its row of ta_assignment_operators in state[0],
 * its kind in state[1]), the right side walked, the write made on leaving. */
/* Whether the identifier at node names an import: an immutable binding, whose assignment the binder
 * turns into its TypeError (ta_pattern_bind_name). */
static bool ta_tree_import_target(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    return reference != TA_RESOLVE_NONE && resolved->references[reference].binding != TA_RESOLVE_NONE &&
        resolved->bindings[resolved->references[reference].binding].kind == TA_BIND_IMPORT;
}

/* Whether node names a const of the function's (a script's const is the realm's, whose write throws
 * itself): its write throws a TypeError once the value is made (SetMutableBinding, 9.1.1.1.5). */
static bool ta_tree_const_target(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding == TA_RESOLVE_NONE) return false;
    uint32_t binding = resolved->references[reference].binding;
    return resolved->bindings[binding].kind == TA_BIND_CONST && !ta_tree_script_binding(lowering, binding);
}

static bool ta_tree_assignment_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage left = frame->node, operator = frame->node;
    ta_tree_write_target writable;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) {
        frame->state[1] = TA_TREE_TARGET_NONE;
        return true;
    }
    /* A member target (o.p, o[k], o.a.b) is written on leaving (ta_tree_member_assignment); [a, b] = v
     * and ({a} = v) are destructuring assignments, bound by ta_tree_bind on leaving. */
    ta_grammar_symbol target = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&left);
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    size_t row = 0, rows = sizeof ta_assignment_operators / sizeof ta_assignment_operators[0];
    while (row < rows && ta_assignment_operators[row].symbol != symbol) ++row;
    if (row == rows) return false;
    /* [a, b] = v and {a} = v unparenthesized with = alone; any other target is a simple one. */
    uint32_t kind = TA_TREE_TARGET_PATTERN;
    if (target != TA_GRAMMAR_array && target != TA_GRAMMAR_object) {
        if (!ta_tree_simple_target(lowering, &left)) return false;
        kind = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&left) == TA_GRAMMAR_member_or_call ?
            TA_TREE_TARGET_MEMBER : TA_TREE_TARGET_LOCAL;
    } else if (ta_ir_source_operation(ta_assignment_operators[row].opcode) != 0) return ta_tree_early_error(lowering, &left, "invalid assignment target");
    tinyparse_tree_cursor_storage named = left;
    /* x = v, x op= v of a name in its dead zone: a ReferenceError (ta_tree_assignment_leave). */
    if (kind == TA_TREE_TARGET_LOCAL && ta_tree_unwrap_target(lowering, &named) && ta_tree_dead_name(lowering, &named))
        kind = TA_TREE_TARGET_DEAD;
    /* x = v of an import x: the binder evaluates v, then throws. */
    else if (kind == TA_TREE_TARGET_LOCAL && ta_ir_source_operation(ta_assignment_operators[row].opcode) == 0 && ta_tree_import_target(lowering, &left))
        kind = TA_TREE_TARGET_PATTERN;
    /* x op= v of an import x (op not a logical one, which may not write): x is read and the operation
     * done, then the write throws, as SetMutableBinding of an immutable binding does. */
    else if (kind == TA_TREE_TARGET_LOCAL && !ta_logical_opcode(ta_ir_source_operation(ta_assignment_operators[row].opcode)) &&
             (ta_tree_import_target(lowering, &left) || ta_tree_const_target(lowering, &left)))
        kind = ta_ir_source_operation(ta_assignment_operators[row].opcode) == 0 ? TA_TREE_TARGET_CONST : TA_TREE_TARGET_IMPORT;
    /* c ||= v, c &&= v, c ??= v of a const: c read and tested; the arm that assigns throws (ta_tree_const_logical). */
    else if (kind == TA_TREE_TARGET_LOCAL && ta_logical_opcode(ta_ir_source_operation(ta_assignment_operators[row].opcode)) &&
             ta_tree_const_target(lowering, &left))
        kind = TA_TREE_TARGET_CONST_LOGICAL;
    if (kind == TA_TREE_TARGET_LOCAL && !ta_tree_writable(lowering, &left, &writable)) {
        if (ta_ir_source_operation(ta_assignment_operators[row].opcode) != 0 || !ta_tree_self_name(lowering, &left)) return false;
        kind = TA_TREE_TARGET_SELF;
    }
    frame->state[0] = (uint32_t)row;
    frame->state[1] = kind;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_right;
    return true;
}

/* x ||= v, x &&= v and x ??= v of a local: x is read, tested, and written only in the arm that
 * assigns (input->left is unused: the local is the left side). */
static bool ta_tree_logical_assignment(ta_tree_lowering *lowering, const ta_tree_logical_input *input, const ta_tree_write_target *target)
{
    const ta_tree_name *name = &target->name;
    ta_ir *ir = &lowering->ir;
    uint32_t value = ta_tree_assert_write(lowering, target, input->right);
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    /* An object, an array or a function into a dynamic local is boxed; a value of another type than a
     * typed local's widens the binding, and the function is lowered again (ta_tree_widen). */
    if (name->type == TA_DYNAMIC && type != TA_DYNAMIC && !ta_tree_scalar(type) && ta_tree_operand(type))
        value = ta_ir_box(ir, value, input->site), type = TA_DYNAMIC;
    if (type != name->type && !(name->type == TA_DYNAMIC && ta_tree_scalar(type)))
        return name->type != TA_DYNAMIC && ta_tree_operand(type) ? (void)ta_tree_widen(lowering, target->binding), false : false;
    /* A local of another type (a BigInt, an object's handle, null) is tested as a tagged value: it
     * widens, and the function is lowered again. */
    if (!ta_tree_scalar(name->type) || name->type == TA_NULL) return (void)ta_tree_widen(lowering, target->binding), false;
    ta_tree_kept kept = {name->index, name->type};
    uint32_t write = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = name->index, .variable = name->type, .value = value});
    uint32_t read = ta_tree_kept_value(ir, &kept), choice;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS) {
        /* A number, a string or a boolean is never nullish: nothing is assigned. */
        if (name->type != TA_DYNAMIC) return ta_tree_push(lowering, read);
        choice = ta_tree_choose(ir, &(ta_tree_choice){ta_tree_nullish(ir, read, &kept), write,
            ta_tree_kept_value(ir, &kept), input->site});
    } else {
        uint32_t test = ta_tree_truth(lowering, read, input->site);
        choice = input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS ?
            ta_tree_choose(ir, &(ta_tree_choice){test, write, ta_tree_kept_value(ir, &kept), input->site}) :
            ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), write, input->site});
    }
    return ta_tree_push(lowering, choice);
}

/* x ||= v, x &&= v and x ??= v of a name no frame local holds (a module's binding, a cell, a
 * global): its value read once into a temporary and tested; written, and the temporary with it,
 * only in the arm that assigns. The expression's value is the temporary's. */
static bool ta_tree_logical_name(ta_tree_lowering *lowering, const ta_tree_logical_input *input, const ta_tree_write_target *target)
{
    const ta_tree_name *name = &target->name;
    ta_ir *ir = &lowering->ir;
    uint32_t value = ta_tree_assert_write(lowering, target, input->right), read = ta_tree_name_read(lowering, name);
    if (value == 0 || read == 0 || !ta_tree_operand(ir->nodes[value].type) || !ta_tree_operand(ir->nodes[read].type)) return false;
    if (ir->nodes[read].type != TA_DYNAMIC) read = ta_ir_box(ir, read, input->site);
    if (ir->nodes[value].type != TA_DYNAMIC) value = ta_ir_box(ir, value, input->site);
    ta_tree_kept kept;
    uint32_t keep = ta_tree_keep(lowering, read, &kept);
    if (keep == 0) return false;
    uint32_t assigned[2] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept.local, .variable = TA_DYNAMIC, .value = value}), 0};
    assigned[1] = ta_tree_name_write(lowering, name, ta_tree_kept_value(ir, &kept));
    if (assigned[1] == 0) return false;
    uint32_t condition;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS)
        condition = ta_tree_nullish(ir, ta_tree_kept_value(ir, &kept), &kept);
    else {
        condition = ta_tree_truth(lowering, ta_tree_kept_value(ir, &kept), input->site);
        if (condition != 0 && input->symbol == TA_GRAMMAR_TOKEN_BAR_BAR_EQUALS)
            condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = condition});
    }
    if (condition == 0) return false;
    uint32_t steps[3] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = keep}), ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = input->site, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {assigned, 2}})}), ta_tree_kept_value(ir, &kept)};
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}}));
}

ta_tree_field_contract ta_tree_pattern_field(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_hint_field field = ta_hint_pattern_field(&(ta_hint_node_query){.syntax = lowering->syntax,
        .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text, .node = node});
    return (ta_tree_field_contract){.slot = field.slot, .value_type = field.value_type,
        .optional = field.optional, .uninitialized = field.uninitialized};
}

uint32_t ta_tree_check_field(ta_tree_lowering *lowering, uint32_t value, ta_tree_field_contract field)
{
    if (value == 0 || field.value_type == 0) return value;
    if (!field.optional && !field.uninitialized) return ta_tree_assert_scalar(lowering, value, field.value_type);
    return ta_tree_assert_optional(lowering, value, field.value_type);
}

uint32_t ta_tree_check_field_write(ta_tree_lowering *lowering, uint32_t value, ta_tree_field_contract field)
{
    field.uninitialized = false;
    return ta_tree_check_field(lowering, value, field);
}

/* The final member target's annotation and predicted slot. Computed keys use the same query as
 * reads; a contract never comes from the runtime representation or from the predicted slot. */
ta_tree_field_contract ta_tree_target_field(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *left)
{
    tinyparse_tree_cursor_storage tail = *left, last_tail = {0};
    ta_tree_field_contract none = {.slot = UINT32_MAX};
    bool found = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return none;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage erased = tail;
        if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&erased) &&
            (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&erased) == TA_GRAMMAR_non_null_bang ||
             ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&erased) == TA_GRAMMAR_type_arguments_instantiation)) continue;
        last_tail = tail;
        found = true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    tinyparse_tree_cursor_storage last = last_tail;
    if (!found) return none;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &last)) {
        last = last_tail;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &last)) return none;
    }
    ta_hint_field field = ta_hint_member_field(&(ta_hint_member_query){.syntax = lowering->syntax,
        .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text, .chain = left,
        .tail = &last_tail, .property = &last, .written = true});
    return (ta_tree_field_contract){.slot = field.slot, .value_type = field.value_type, .optional = field.optional,
        .uninitialized = field.uninitialized};
}

/* A member target's key for a read and a write of the same reference (o[k]++, o[k] += v, o[k] ||= v):
 * converted to a property key once (ECMA-262 7.1.19), after the object (kept in kept_object) is
 * known not to be undefined or null, whose read throws the TypeError before the key is converted.
 * A string, a number or a symbol is its own key. Its value is the key, boxed; kept_key is used. */
typedef struct { uint32_t key, kept_object, kept_key, site; } ta_tree_once_key;

static uint32_t ta_tree_key_once(ta_tree_lowering *lowering, const ta_tree_once_key *input)
{
    ta_ir *ir = &lowering->ir;
    uint8_t type = ir->nodes[input->key].type;
    uint32_t key = ta_ir_box(ir, input->key, input->site);
    if (key == 0 || type == TA_STRING || type == TA_NUMBER || type == TA_SYMBOL) return key;
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = input->kept_key, .variable = TA_DYNAMIC, .value = key});
    ta_tree_kept object = {.local = input->kept_object, .type = TA_DYNAMIC};
    uint32_t test = ta_tree_nullish(ir, ta_tree_kept_value(ir, &object), &object);
    uint32_t named = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_NAME,
        .type = TA_DYNAMIC, .site = input->site, .arguments = {(uint32_t[]){
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = input->kept_key, .type = TA_DYNAMIC})}, 1}});
    uint32_t choice = ta_tree_choose(ir, &(ta_tree_choice){test,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = input->kept_key, .type = TA_DYNAMIC}), named, input->site});
    if (choice == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){set, choice}, 2}});
}

typedef struct {
    const ta_tree_reference *reference;
    ta_tree_field_contract field;
} ta_tree_member_contract;

/* o.p ||= v, o.p &&= v and o.p ??= v (13.15.2): the object and the key evaluated once and kept,
 * the property read and tested, and written, by property_write, only in the arm that assigns
 * (input->left is unused). */
static bool ta_tree_member_logical(ta_tree_lowering *lowering, const ta_tree_logical_input *input, const ta_tree_member_contract *target)
{
    ta_ir *ir = &lowering->ir;
    const ta_tree_reference *member = target->reference;
    uint32_t site = input->site;
    uint32_t kept_object = ta_tree_temporary(lowering, TA_DYNAMIC), kept_key = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (kept_object == UINT32_MAX || kept_key == UINT32_MAX) return false;
    uint32_t object = ta_ir_box(ir, member->object, site);
    uint32_t key = ta_tree_key_once(lowering, &(ta_tree_once_key){member->key, kept_object, kept_key, site});
    uint32_t checked = ta_tree_check_field_write(lowering, input->right, target->field);
    uint32_t value = checked != 0 ? ta_ir_box(ir, checked, site) : 0;
    if (object == 0 || key == 0 || value == 0) return false;
    uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
        .site = site, .arguments = {(uint32_t[]){
            ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_object, .variable = TA_DYNAMIC, .value = object}),
            ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_key, .variable = TA_DYNAMIC, .value = key})}, 2}});
    if (target->field.value_type != 0) {
        read = ta_tree_check_field(lowering, read, target->field);
        if (read == 0) return false;
        read = ta_ir_box(ir, read, site);
    }
    ta_tree_kept kept;
    uint32_t first = ta_tree_keep(lowering, read, &kept);
    if (first == 0) return false;
    uint32_t write = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_object, .type = TA_DYNAMIC}),
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_key, .type = TA_DYNAMIC}), value}, 3}});
    uint32_t choice;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS)
        choice = ta_tree_choose(ir, &(ta_tree_choice){ta_tree_nullish(ir, first, &kept), write, ta_tree_kept_value(ir, &kept), site});
    else {
        uint32_t test = ta_tree_truth(lowering, first, site);
        choice = input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS ?
            ta_tree_choose(ir, &(ta_tree_choice){test, write, ta_tree_kept_value(ir, &kept), site}) :
            ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), write, site});
    }
    if (choice != 0 && ta_tree_discarded(lowering)) choice = ta_ir_drop(ir, (ta_ir_drop_fields){.value = choice});
    return choice != 0 && ta_tree_push(lowering, choice);
}

/* Whether a member target is on super: super.name or super[key] (ta_tree_super_place_setup). */
static bool ta_tree_super_target(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *target)
{
    tinyparse_tree_cursor_storage head = *target;
    return ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)target) == TA_GRAMMAR_member_or_call &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) && ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_kw_super;
}

/* super.p = v and super.p op= v (13.15.2 with 13.3.7): the place set up (this, the key, the base),
 * the value made, written with this as the receiver; the expression's value is the value written. */
static bool ta_tree_super_assignment(ta_tree_lowering *lowering, const ta_tree_operation_input *input,
                                     const tinyparse_tree_cursor_storage *left)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_super_place place = {.read = input->opcode != 0};
    uint32_t setup = ta_tree_super_place_setup(lowering, left, &place), value = input->right;
    if (setup == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
    if (input->opcode != 0) {
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){input->opcode, ta_tree_super_get(lowering, &place), value,
            input->site});
        if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
    }
    /* The write lands on this's own field (TypeScript forbids an accessor over a field), so it
     * meets that field's contract. */
    if ((value = ta_tree_check_field_write(lowering, value, ta_tree_target_field(lowering, left))) == 0) return false;
    uint32_t kept = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (kept == UINT32_MAX || (value = ta_ir_box(ir, value, input->site)) == 0) return false;
    uint32_t written = ta_tree_super_set(lowering, &place, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept,
        .variable = TA_DYNAMIC, .value = value}));
    if (written == 0) return false;
    if (ta_tree_discarded(lowering))
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){setup, written}, 2}}));
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){setup, written,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC})}, 3}}));
}

/* super.p ||= v, &&= v and ??= v (13.15.2): the place set up and read once; v is evaluated and
 * written only in the arm that assigns, whose value is v; the other arm's is the value read. */
static bool ta_tree_super_logical(ta_tree_lowering *lowering, const ta_tree_logical_input *input,
                                  const tinyparse_tree_cursor_storage *left)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_super_place place = {.read = true};
    uint32_t setup = ta_tree_super_place_setup(lowering, left, &place), site = input->site;
    uint32_t read = setup != 0 ? ta_tree_super_get(lowering, &place) : 0;
    uint32_t assigned = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (read == 0 || assigned == UINT32_MAX || !ta_tree_operand(ir->nodes[input->right].type)) return false;
    uint32_t value = ta_tree_check_field_write(lowering, input->right, ta_tree_target_field(lowering, left));
    value = value != 0 ? ta_ir_box(ir, value, site) : 0;
    uint32_t written = value != 0 ? ta_tree_super_set(lowering, &place, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
        .local = assigned, .variable = TA_DYNAMIC, .value = value})) : 0;
    if (written == 0) return false;
    uint32_t write = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){written,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = assigned, .type = TA_DYNAMIC})}, 2}});
    ta_tree_kept kept;
    uint32_t first = ta_tree_keep(lowering, read, &kept), choice;
    if (first == 0) return false;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS)
        choice = ta_tree_choose(ir, &(ta_tree_choice){ta_tree_nullish(ir, first, &kept), write, ta_tree_kept_value(ir, &kept), site});
    else {
        uint32_t test = ta_tree_truth(lowering, first, site);
        choice = input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS ?
            ta_tree_choose(ir, &(ta_tree_choice){test, write, ta_tree_kept_value(ir, &kept), site}) :
            ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), write, site});
    }
    if (choice == 0) return false;
    uint32_t result = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){setup, choice}, 2}});
    if (ta_tree_discarded(lowering)) result = ta_ir_drop(ir, (ta_ir_drop_fields){.value = result});
    return ta_tree_push(lowering, result);
}

/* A read or a write by the name "length" names it by the built-in key (TA_FIELD_LENGTH), not by the program's
 * literal: the runtime answers an array's, a string's and a typed array's own length by that one
 * reference. Any other name stays the program's. */
static uint32_t ta_tree_member_name(ta_ir *ir, uint32_t key)
{
    ta_bytes units;
    if (!ta_literal_utf16_at((ta_bytes){ir->program->data.data, ir->program->data.length}, (uint32_t)ir->nodes[key].bits, &units) ||
        !ta_equal(units, (ta_bytes){ta_length_units, sizeof ta_length_units})) return key;
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_FIELD_LENGTH, .type = TA_STRING});
}

/* o.p = v and o.p op= v (13.15.2): the object and the key are evaluated before the value, and
 * PROPERTY_WRITE gives the value written. A compound one keeps both in temporaries for its read.
 * A property the receiver's shape lists is read with shape_read and written with shape_write at its
 * predicted slot, its key the interned name. A logical one is ta_tree_member_logical's. */
static bool ta_tree_member_assignment(ta_tree_lowering *lowering, const ta_tree_frame *frame, const tinyparse_tree_cursor_storage *left)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint8_t opcode = ta_ir_source_operation(ta_assignment_operators[frame->state[0]].opcode);
    if (values.count != 1 || !ta_tree_operand(ir->nodes[values.nodes[0]].type)) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node), value = values.nodes[0];
    if (ta_tree_super_target(lowering, left))
        return ta_logical_opcode(opcode) ?
            ta_tree_super_logical(lowering, &(ta_tree_logical_input){ta_assignment_operators[frame->state[0]].symbol, 0, value, site}, left) :
            ta_tree_super_assignment(lowering, &(ta_tree_operation_input){opcode, 0, value, site}, left);
    ta_tree_reference member;
    if (!ta_tree_member_reference(lowering, left, &member) || !ta_tree_operand(ir->nodes[member.object].type) ||
        !ta_tree_operand(ir->nodes[member.key].type)) return false;
    ta_tree_field_contract field = ta_tree_target_field(lowering, left);
    if (ta_logical_opcode(opcode))
        return ta_tree_member_logical(lowering, &(ta_tree_logical_input){ta_assignment_operators[frame->state[0]].symbol, 0, value, site},
            &(ta_tree_member_contract){&member, field});
    if (opcode == 0 && field.value_type != 0) {
        value = ta_tree_check_field_write(lowering, value, field);
        if (value == 0) return false;
    }
    int32_t slot = field.slot != UINT32_MAX && ir->nodes[member.key].type == TA_STRING &&
        ir->nodes[member.key].kind == TA_IR_I32_CONST ? (int32_t)field.slot : -1;
    /* A constructor's direct this.name assignment commonly creates the property; shape_write
     * only accelerates an existing own slot. Keep other receivers and later method updates. */
    const ta_lexical *lexical = lowering->body->lexical;
    if (opcode == 0 && member.direct_this && lexical != NULL && lexical->source.callable_kind >= TA_JS_CLASS) slot = -1;
    if (slot >= 0) {
        uint32_t object = ta_ir_box(ir, member.object, site);
        if (opcode != 0) {
            uint32_t kept = ta_tree_temporary(lowering, TA_DYNAMIC);
            if (kept == UINT32_MAX) return false;
            /* The write's receiver is evaluated first and kept; the read, inside the value, reads it back. */
            object = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept, .variable = TA_DYNAMIC, .value = object});
            uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                    ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC}),
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)ir->nodes[member.key].bits, .type = TA_STRING}),
                    ta_tree_word(ir, slot)}, 3}});
            if (field.value_type != 0) {
                read = ta_tree_check_field(lowering, read, field);
                if (read == 0) return false;
            }
            value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, site});
            if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
            if (field.value_type != 0) {
                value = ta_tree_check_field_write(lowering, value, field);
                if (value == 0) return false;
            }
        }
        uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_WRITE,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){object, member.key, ta_tree_word(ir, slot),
                ta_ir_box(ir, value, site)}, 4}});
        if (ta_tree_discarded(lowering)) written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = written});
        return ta_tree_push(lowering, written);
    }
    if (slot == -1 && opcode == 0 && ir->nodes[member.object].type == TA_ARRAY && ir->nodes[member.key].type == TA_NUMBER) {
        uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_WRITE,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){member.object, member.key, ta_ir_box(ir, value, site)}, 3}});
        if (ta_tree_discarded(lowering)) written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = written});
        return ta_tree_push(lowering, written);
    }
    bool named = ir->nodes[member.key].type == TA_STRING && ir->nodes[member.key].kind == TA_IR_I32_CONST;
    uint32_t object = ta_ir_box(ir, member.object, site),
             key = opcode == 0 ? ta_ir_box(ir, named ? ta_tree_member_name(ir, member.key) : member.key, site) : 0;
    if (opcode != 0) {
        uint32_t kept_object = ta_tree_temporary(lowering, TA_DYNAMIC), kept_key = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (kept_object == UINT32_MAX || kept_key == UINT32_MAX) return false;
        object = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_object, .variable = TA_DYNAMIC, .value = object});
        if ((key = ta_tree_key_once(lowering, &(ta_tree_once_key){member.key, kept_object, kept_key, site})) == 0) return false;
        key = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_key, .variable = TA_DYNAMIC, .value = key});
        uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_object, .type = TA_DYNAMIC}),
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_key, .type = TA_DYNAMIC})}, 2}});
        if (field.value_type != 0) {
            read = ta_tree_check_field(lowering, read, field);
            if (read == 0) return false;
        }
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, site});
        if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
        if (field.value_type != 0) {
            value = ta_tree_check_field_write(lowering, value, field);
            if (value == 0) return false;
        }
    }
    uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){object, key, ta_ir_box(ir, value, site)}, 3}});
    if (ta_tree_discarded(lowering)) written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = written});
    return ta_tree_push(lowering, written);
}

/* c ||= v, c &&= v and c ??= v of a const (13.15.2): c read and tested; the arm that assigns
 * evaluates v and throws a TypeError (SetMutableBinding); the other is c's value. */
static bool ta_tree_const_logical(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children assigned = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage left = frame->node;
    uint32_t site = ta_tree_site(lowering, &frame->node), offset;
    uint32_t value = assigned.count == 1 ? assigned.nodes[0] : 0;
    uint32_t read = value != 0 && ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) && ta_tree_unwrap_target(lowering, &left) ?
        ta_tree_read(lowering, &left) : 0;
    if (read == 0 || !ta_tree_operand(ir->nodes[read].type) || !ta_tree_operand(ir->nodes[value].type) ||
        (read = ta_ir_box(ir, read, site)) == 0 ||
        !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){
            .kind = TA_WORD, .text = ta_text("Assignment to constant variable.")}}, &offset)) return false;
    lowering->program->exception_tag = true;
    uint32_t write = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){
        ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}),
        ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)offset, .site = site}),
        ta_tree_undefined(ir)}, 3}});
    ta_tree_kept kept;
    uint32_t first = ta_tree_keep(lowering, read, &kept), choice;
    if (first == 0) return false;
    ta_grammar_symbol symbol = ta_assignment_operators[frame->state[0]].symbol;
    if (symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS)
        choice = ta_tree_choose(ir, &(ta_tree_choice){ta_tree_nullish(ir, first, &kept), write, ta_tree_kept_value(ir, &kept), site});
    else {
        uint32_t test = ta_tree_truth(lowering, first, site);
        choice = symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS ?
            ta_tree_choose(ir, &(ta_tree_choice){test, write, ta_tree_kept_value(ir, &kept), site}) :
            ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), write, site});
    }
    if (choice != 0 && ta_tree_discarded(lowering)) choice = ta_ir_drop(ir, (ta_ir_drop_fields){.value = choice});
    return choice != 0 && ta_tree_push(lowering, choice);
}

static bool ta_tree_assignment_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage left = frame->node;
    if (frame->state[1] == TA_TREE_TARGET_NONE) {
        ta_ir_children kept = ta_tree_values(lowering, frame);
        return kept.count == 1 && ta_tree_push(lowering, kept.nodes[0]);
    }
    if (frame->state[1] == TA_TREE_TARGET_MEMBER)
        return ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) && ta_tree_unwrap_target(lowering, &left) &&
            ta_tree_member_assignment(lowering, frame, &left);
    if (frame->state[1] == TA_TREE_TARGET_CONST_LOGICAL) return ta_tree_const_logical(lowering, frame);
    if (frame->state[1] == TA_TREE_TARGET_DEAD) {
        /* x = v evaluates v, then PutValue throws; x op= v throws on reading x, before v (13.15.2). */
        ta_ir_children assigned = ta_tree_values(lowering, frame);
        ta_ir *ir = &lowering->ir;
        uint32_t thrown = assigned.count == 1 && ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) &&
            ta_tree_unwrap_target(lowering, &left) ? ta_tree_dead_zone_throw(lowering, &left) : 0;
        if (thrown == 0) return false;
        uint32_t value = assigned.nodes[0];
        if (ta_ir_source_operation(ta_assignment_operators[frame->state[0]].opcode) != 0) return ta_tree_push(lowering, thrown);
        if (!ta_tree_operand(ir->nodes[value].type)) return false;
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){
            ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}), thrown}, 2}}));
    }
    if (frame->state[1] == TA_TREE_TARGET_SELF || frame->state[1] == TA_TREE_TARGET_IMPORT ||
        frame->state[1] == TA_TREE_TARGET_CONST) {
        /* The value is evaluated, then the write throws. */
        ta_ir_children assigned = ta_tree_values(lowering, frame);
        ta_ir *ir = &lowering->ir;
        uint32_t offset, value = assigned.count == 1 ? assigned.nodes[0] : 0;
        if (value != 0 && frame->state[1] == TA_TREE_TARGET_CONST) {
            /* c = v: v, then c read (a ReferenceError in its dead zone, as PutValue's) before the TypeError. */
            uint32_t read = ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) && ta_tree_unwrap_target(lowering, &left) ?
                ta_tree_read(lowering, &left) : 0;
            if (read == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
            value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[read].type, .body = {(uint32_t[]){
                ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}), read}, 2}});
        }
        if (value != 0 && frame->state[1] == TA_TREE_TARGET_IMPORT) {
            uint8_t opcode = ta_ir_source_operation(ta_assignment_operators[frame->state[0]].opcode);
            uint32_t read = ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) && ta_tree_unwrap_target(lowering, &left) ?
                ta_tree_read(lowering, &left) : 0;
            if (read == 0) return false;
            value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, ta_tree_site(lowering, &frame->node)});
        }
        if (value == 0 || ir->nodes[value].type == TA_VOID ||
            !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){
                .kind = TA_WORD, .text = ta_text("Assignment to constant variable.")}}, &offset)) return false;
        lowering->program->exception_tag = true;
        uint32_t statements[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}),
            ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)offset,
                .site = ta_tree_site(lowering, &frame->node)}), ta_tree_undefined(ir)};
        /* A tagged value after the throw, never reached, so a declaration may take it (const x = (c = 1)). */
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 3}}));
    }
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_tree_write_target target;
    if (values.count != 1 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) || !ta_tree_unwrap_target(lowering, &left))
        return false;
    if (frame->state[1] == TA_TREE_TARGET_PATTERN) return ta_tree_destructure(lowering, &left, values.nodes[0]);
    if (!ta_tree_writable(lowering, &left, &target)) return false;
    uint8_t opcode = ta_ir_source_operation(ta_assignment_operators[frame->state[0]].opcode);
    uint32_t value = values.nodes[0];
    if (ta_logical_opcode(opcode) && target.name.kind != TA_TREE_NAME_LOCAL) return ta_tree_logical_name(lowering, &(ta_tree_logical_input){
        ta_assignment_operators[frame->state[0]].symbol, 0, values.nodes[0], ta_tree_site(lowering, &frame->node)}, &target);
    if (ta_logical_opcode(opcode)) return ta_tree_logical_assignment(lowering, &(ta_tree_logical_input){
        ta_assignment_operators[frame->state[0]].symbol, 0, values.nodes[0], ta_tree_site(lowering, &frame->node)}, &target);
    if (opcode != 0) {
        uint32_t read = ta_tree_name_read(lowering, &target.name);
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, ta_tree_site(lowering, &frame->node)});
    }
    return ta_tree_write(lowering, &target, value);
}

/* ++ and -- of a member, o.p++ and --o[k] (13.4.2.1, 13.4.4.1): the object and the key evaluated
 * once and kept, the old value read and made numeric (value_update by 0), the new one written; the
 * expression's value is the new one before, the old one after. */
/* An update's place and direction, and its throw site. */
typedef struct { bool prefix, increment; uint32_t site; } ta_tree_update_form;

/* ++ and -- of super.p and super[k]: the place set up once, the old value read and made numeric. */
static bool ta_tree_super_update(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *argument, ta_tree_update_form form)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_super_place place = {.read = true};
    uint32_t setup = ta_tree_super_place_setup(lowering, argument, &place);
    uint32_t saved = ta_tree_temporary(lowering, TA_DYNAMIC), result = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (setup == 0 || saved == UINT32_MAX || result == UINT32_MAX) return false;
    uint32_t read = ta_tree_super_get(lowering, &place);
    if (read == 0) return false;
    uint32_t kept = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = saved, .variable = TA_DYNAMIC,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = form.site, .arguments = {(uint32_t[]){read, ta_tree_word(ir, 0)}, 2}})});
    uint32_t value = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = result, .variable = TA_DYNAMIC,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = form.site, .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = TA_DYNAMIC}),
                ta_tree_word(ir, form.increment ? 1 : -1)}, 2}})});
    uint32_t written = ta_tree_super_set(lowering, &place, value);
    if (written == 0) return false;
    if (ta_tree_discarded(lowering))
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){setup, kept, written}, 3}}));
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){setup, kept, written,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = form.prefix ? result : saved, .type = TA_DYNAMIC})}, 4}}));
}

static bool ta_tree_member_update(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *argument, ta_tree_update_form form)
{
    ta_ir *ir = &lowering->ir;
    if (ta_tree_super_target(lowering, argument)) return ta_tree_super_update(lowering, argument, form);
    ta_tree_reference member;
    if (!ta_tree_member_reference(lowering, argument, &member) || !ta_tree_operand(ir->nodes[member.object].type) ||
        !ta_tree_operand(ir->nodes[member.key].type)) return false;
    ta_tree_field_contract field = ta_tree_target_field(lowering, argument);
    bool numeric = field.value_type == TA_NUMBER && !field.optional && !field.uninitialized;
    uint8_t type = numeric ? TA_NUMBER : TA_DYNAMIC;
    uint32_t kept_object = ta_tree_temporary(lowering, TA_DYNAMIC), kept_key = ta_tree_temporary(lowering, TA_DYNAMIC);
    uint32_t saved = ta_tree_temporary(lowering, type);
    if (kept_object == UINT32_MAX || kept_key == UINT32_MAX || saved == UINT32_MAX) return false;
    uint32_t object = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_object, .variable = TA_DYNAMIC,
        .value = ta_ir_box(ir, member.object, form.site)});
    uint32_t once = ta_tree_key_once(lowering, &(ta_tree_once_key){member.key, kept_object, kept_key, form.site});
    if (once == 0) return false;
    uint32_t key = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_key, .variable = TA_DYNAMIC, .value = once});
    uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
        .site = form.site, .arguments = {(uint32_t[]){object, key}, 2}});
    if (field.value_type != 0) {
        read = ta_tree_check_field(lowering, read, field);
        if (read == 0) return false;
        if (!numeric) read = ta_ir_box(ir, read, form.site);
    }
    /* The old value is kept first: the write's object and key are read back after it. */
    uint32_t old = numeric ? read :
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = form.site, .arguments = {(uint32_t[]){read, ta_tree_word(ir, 0)}, 2}});
    uint32_t kept = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = saved, .variable = type, .value = old});
    uint32_t previous = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = type});
    /* A required number stays scalar through the update, regardless of how its key was computed.
     * Adding or subtracting one cannot violate the checked number contract. */
    uint32_t value = numeric ?
        ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = form.increment ? TA_IR_OP_F64_ADD : TA_IR_OP_F64_SUB,
            .type = TA_NUMBER, .left = previous, .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})}) :
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = form.site, .arguments = {(uint32_t[]){previous, ta_tree_word(ir, form.increment ? 1 : -1)}, 2}});
    if (field.value_type != 0 && !numeric) {
        value = ta_tree_check_field_write(lowering, value, field);
        if (value == 0) return false;
        value = ta_ir_box(ir, value, form.site);
    }
    bool discarded = ta_tree_discarded(lowering);
    uint32_t result = saved;
    if (numeric) {
        /* Keep a prefix result before entering a setter, rather than reading the property again
         * or unboxing PROPERTY_WRITE's tagged result. A postfix result is the saved old scalar. */
        if (form.prefix && !discarded) {
            result = ta_tree_temporary(lowering, TA_NUMBER);
            if (result == UINT32_MAX) return false;
            value = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = result, .variable = TA_NUMBER, .value = value});
        }
        value = ta_ir_box(ir, value, form.site);
    }
    if (value == 0) return false;
    uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE,
        .type = TA_DYNAMIC, .site = form.site, .arguments = {(uint32_t[]){
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_object, .type = TA_DYNAMIC}),
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_key, .type = TA_DYNAMIC}), value}, 3}});
    if (discarded)
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){
            kept, ta_ir_drop(ir, (ta_ir_drop_fields){.value = written})}, 2}}));
    if (numeric)
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {(uint32_t[]){
            kept, ta_ir_drop(ir, (ta_ir_drop_fields){.value = written}),
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = result, .type = TA_NUMBER})}, 3}}));
    if (form.prefix)
        return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){kept, written}, 2}}));
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){
        kept, ta_ir_drop(ir, (ta_ir_drop_fields){.value = written}),
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = TA_DYNAMIC})}, 3}}));
}

/* c++ and --c of a const or an import: c read and made numeric (ToNumeric may run guest code), then the write
 * throws a TypeError. */
static bool ta_tree_const_update(ta_tree_lowering *lowering, ta_tree_frame *frame, const tinyparse_tree_cursor_storage *argument)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node), read = ta_tree_read(lowering, argument), offset;
    if (read == 0 || !ta_tree_operand(ir->nodes[read].type) ||
        !ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){
            .kind = TA_WORD, .text = ta_text("Assignment to constant variable.")}}, &offset)) return false;
    frame->visit = TA_TREE_NONE;
    lowering->program->exception_tag = true;
    uint32_t numeric = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
        .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, read, site), ta_tree_word(ir, 0)}, 2}});
    uint32_t statements[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = numeric}),
        ta_ir_throw_error(ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)offset, .site = site}),
        ta_tree_undefined(ir)};
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 3}}));
}

/* ++ and -- of a local, a cell or a module binding of number or dynamic type: prefix or postfix by the operator's place. */
static bool ta_tree_update(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage argument = frame->node, child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    ta_tree_write_target target;
    /* An operand with only non-null assertions after it (x!): TypeScript's assertion erases to it. */
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &child)) {
        frame->visit = TA_TREE_FIELD;
        frame->field = TA_GRAMMAR_FIELD_argument;
        return ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument);
    }
    child = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument) || !ta_tree_simple_target(lowering, &argument)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&argument) == TA_GRAMMAR_member_or_call) {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        bool before = ta_field(lowering->syntax, cursor) == TA_GRAMMAR_FIELD_operator;
        child = frame->node;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &child)) return false;
        frame->visit = TA_TREE_NONE;
        return ta_tree_member_update(lowering, &argument, (ta_tree_update_form){before,
            ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_PLUS_PLUS, ta_tree_site(lowering, &frame->node)});
    }
    /* An import binding is immutable as a const is (ECMA-262 9.1.1.5.5's CreateImportBinding). */
    if (ta_tree_const_target(lowering, &argument) || ta_tree_import_target(lowering, &argument))
        return ta_tree_const_update(lowering, frame, &argument);
    if (!ta_tree_writable(lowering, &argument, &target)) return false;
    ta_tree_name name = target.name;
    /* A captured binding's cell holds it tagged; a cell of numbers reads a checked number. */
    if (name.kind == TA_TREE_NAME_CELL && name.type != TA_NUMBER) name.type = TA_DYNAMIC;
    target.name = name;
    /* A local of another kind (a boolean, a string) is lowered again as dynamic: ++ makes it numeric. */
    if (name.type != TA_NUMBER && name.type != TA_DYNAMIC) return ta_tree_widen(lowering, target.binding);
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    frame->visit = TA_TREE_NONE;
    bool prefix = ta_field(lowering->syntax, cursor) == TA_GRAMMAR_FIELD_operator;
    child = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &child)) return false;
    bool increment = ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_PLUS_PLUS;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    bool discarded = ta_tree_discarded(lowering);
    uint32_t old = ta_tree_name_read(lowering, &name), saved = 0;
    if (!prefix && !discarded) {
        saved = ta_tree_temporary(lowering, name.type);
        if (saved == UINT32_MAX) return false;
        /* x++ gives ToNumeric(x), signed zero and BigInt kept. */
        if (name.type == TA_DYNAMIC)
            old = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
                .site = site, .arguments = {(uint32_t[]){old, ta_tree_word(ir, 0)}, 2}});
        old = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = saved, .variable = name.type, .value = old});
    }
    uint32_t value = name.type == TA_NUMBER ?
        ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = increment ? TA_IR_OP_F64_ADD : TA_IR_OP_F64_SUB, .type = TA_NUMBER,
            .left = old, .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})}) :
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){old, ta_tree_word(ir, increment ? 1 : -1)}, 2}});
    if (prefix || discarded) return ta_tree_write(lowering, &target, value);
    value = ta_tree_assert_write(lowering, &target, value);
    if (value == 0) return false;
    uint32_t write = ta_tree_name_write(lowering, &name, value);
    if (write == 0) return false;
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = name.type});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = name.type, .body = {(uint32_t[]){write, result}, 2}}));
}

/* The cursor moved past comments, spaces and TypeScript's type arguments, f<T>(x), which erase:
 * false when nothing else follows. */
static bool ta_tree_tail_skip(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor)
{
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_type_arguments && symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment &&
            symbol != TA_GRAMMAR_Space) return true;
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
}

/* A tail's first child (a comment before the tail's dot is its child: o.f() // c, then .g()). */
static bool ta_tree_tail_first(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor)
{
    return tinyparse_tree_cursor_goto_first_child(cursor) && ta_tree_tail_skip(lowering, cursor);
}

/* The child after ?. in a tail: a name, [, ( or a template, past a space (a ?. b). */
static bool ta_tree_tail_next(const ta_tree_lowering *lowering, tinyparse_tree_cursor *cursor)
{
    return tinyparse_tree_cursor_goto_next_sibling(cursor) && ta_tree_tail_skip(lowering, cursor);
}

/* A direct call of a top-level function: f(arguments), the first tail after the name. The callee is
 * settled on entering, the call made when its tail is left (ta_tree_tail_leave). */
static bool ta_tree_call_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = frame->node, tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return false;
    /* The first tail after the head is the call; the tails after it read its result. */
    tail = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail)
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    tinyparse_tree_cursor_storage first = tail;
    if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments) return false;
    uint32_t binding = ta_tree_binding_at(lowering, &head);
    const ta_callback_specialization *formal = binding == TA_RESOLVE_NONE ? NULL :
        ta_callback_formal_for(lowering, binding);
    if (formal != NULL) {
        frame->callback_formal = formal;
        frame->state[0] = 0;
        return true;
    }
    ta_tree_name name = ta_tree_resolve(lowering, &head);
    uint32_t definition = name.kind == TA_TREE_NAME_FUNCTION ? name.index : UINT32_MAX;
    if (definition == UINT32_MAX && binding != TA_RESOLVE_NONE)
        definition = ta_callable_definition((ta_callable_source){lowering->program, lowering->place->source_index,
            lowering->resolved}, binding);
    if (definition == UINT32_MAX) return false;
    uint32_t call = ta_resolve_find((ta_resolve_table){lowering->resolved->calls, lowering->resolved->call_count,
        sizeof *lowering->resolved->calls}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&head));
    frame->state[0] = definition;
    frame->call = call;
    return true;
}

/* What a call through the dispatch driver calls: a method with its receiver, a function with
 * undefined. */
typedef struct {
    uint32_t receiver, callee;
    uint32_t site; /* Where a callee that is not callable is reported (ta_tree_callee_site); 0: the tail's start. */
    /* A stable captured callee's one-based closure (ta_tree_stable_call), the callee the closure
     * its binding holds: the call enters that closure's entry (TA_CALL_CLOSURE). 0: the dispatch. */
    uint32_t closure;
} ta_tree_dispatch_target;

/* The arguments node of a call tail or a new expression, false for none. */
static bool ta_tree_argument_node(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node,
                                  tinyparse_tree_cursor_storage *arguments)
{
    *arguments = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)arguments;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    do if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_arguments) return true;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return false;
}

/* Whether the arguments node has a spread argument. */
/* Whether a child of an argument list is an argument: not its punctuation, its spaces or a comment. */
static bool ta_tree_argument_symbol(ta_grammar_symbol symbol)
{
    return symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
        symbol != TA_GRAMMAR_TOKEN_COMMA && symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment &&
        symbol != TA_GRAMMAR_block_comment && symbol != TA_GRAMMAR_html_comment;
}

/* Whether a call passes its arguments as a list (ta_tree_spread_dispatch): one that spreads, or one
 * with more arguments than the frame holds, whose callee takes those past it at run time
 * (d-call-overflow). */
static bool ta_tree_by_list(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage arguments;
    if (!ta_tree_argument_node(lowering, node, &arguments)) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t count = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_spread_element) return true;
        if (ta_tree_argument_symbol(symbol)) ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return count > lowering->program->arity;
}

uint32_t ta_tree_spread_dispatch(ta_tree_lowering *lowering, const ta_tree_spread_call *call)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity, site = call->site;
    tinyparse_tree_cursor_storage arguments = *call->arguments;
    if (arity + 3 > TA_MAX_OPERANDS) return 0;
    /* Its steps, one per argument and a few more, are attached as they are made, however many. */
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site}), operands[2];
    for (uint32_t index = 0; index < 2; ++index) {
        uint32_t value = call->operands[index];
        if (index == 1 && value == call->operands[0]) { operands[1] = operands[0]; break; }
        operands[index] = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (operands[index] == UINT32_MAX) return 0;
        ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = operands[index], .variable = TA_DYNAMIC, .value = value}));
    }
    uint32_t list = ta_tree_temporary(lowering, TA_ARRAY), length = ta_tree_temporary(lowering, TA_BOOLEAN);
    if (list == UINT32_MAX || length == UINT32_MAX) return 0;
    ta_ir_children none = {0};
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list, .variable = TA_ARRAY,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY,
            .site = site, .arguments = none})}));
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
    uint32_t next = 0;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (!ta_tree_argument_symbol(symbol)) continue;
        if (next == call->values.count) return 0;
        uint32_t value = call->values.nodes[next++];
        uint8_t type = ir->nodes[value].type;
        if (symbol == TA_GRAMMAR_spread_element) {
            uint32_t spread = ta_tree_spread(lowering, &(ta_tree_spread_request){list, value, site});
            if (spread == 0) return 0;
            ta_ir_attach(ir, root, spread);
            continue;
        }
        if (!ta_tree_operand(type)) return 0;
        uint32_t appended[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}),
                                type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site)};
        ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list, .variable = TA_ARRAY,
            .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY,
                .site = site, .arguments = {appended, 2}})}));
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (next != call->values.count) return 0;
    uint32_t boxed = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list, .type = TA_ARRAY}), site);
    /* The callee too: a list wider than the frame passes when the callee cannot read the rest, or is
     * Function or its kin, which takes the list whole (d-wide-spread). */
    uint32_t callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = operands[1], .type = TA_DYNAMIC});
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = length, .variable = TA_BOOLEAN,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH,
            .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){boxed, ta_tree_word(ir, (int32_t)arity), callee}, 3}})}));
    uint32_t lanes[TA_MAX_OPERANDS + 3];
    lanes[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = operands[0], .type = TA_DYNAMIC});
    lanes[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = operands[1], .type = TA_DYNAMIC});
    for (uint32_t lane = 0; lane < arity; ++lane) {
        uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list,
                .type = TA_ARRAY}), site), ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)lane}), site)}, 2}});
        uint32_t supplied = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
            .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length, .type = TA_BOOLEAN}), .right = ta_tree_word(ir, (int32_t)lane)});
        uint32_t absent = ta_tree_undefined(ir);
        lanes[2 + lane] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = supplied,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&read, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&absent, 1}})});
    }
    lanes[2 + arity] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length, .type = TA_BOOLEAN});
    ta_ir_attach(ir, root, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = call->definition, .type = TA_DYNAMIC,
        .frame = call->definition == TA_CALL_DISPATCH ? TA_IR_CALL_FRAME : TA_IR_CALL_ARGUMENTS,
        .site = site, .arguments = {lanes, arity + 3}}));
    return ir->failed ? 0 : root;
}

/* A known-count call keeps its receiver, callee and typed arguments until selection.
 * 0 refuses more arguments than the frame holds. */
static uint32_t ta_tree_dispatch(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_tree_dispatch_target target)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    tinyparse_tree_cursor_storage list;
    if (target.receiver != 0 && target.callee != 0 && ta_tree_by_list(lowering, &frame->node) &&
        ta_tree_argument_node(lowering, &frame->node, &list))
        return ta_tree_spread_dispatch(lowering, &(ta_tree_spread_call){&list, values, {target.receiver, target.callee},
            TA_CALL_DISPATCH, target.site ? target.site : ta_tree_site(lowering, &frame->node)});
    uint32_t arity = lowering->program->arity, site = target.site ? target.site : ta_tree_site(lowering, &frame->node);
    if (target.receiver == 0 || target.callee == 0 || values.count > arity || arity + 3 > TA_MAX_OPERANDS) return 0;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    arguments[0] = target.receiver;
    arguments[1] = target.callee;
    /* Keep the arguments' types through inlining and refinement. Representation supplies
     * the tagged operands for calls that still need the dispatch ABI. */
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        arguments[2 + index] = value;
    }
    bool closure = target.closure != 0 && values.count < TA_CLOSURE_ADAPTERS &&
        ta_address_definition(lowering->body, lowering->program->definitions + target.closure - 1);
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = closure ? TA_CALL_CLOSURE + target.closure - 1 : TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = site, .arguments = {arguments, values.count + 2}});
}

/* The typed entry binds patterns and evaluates defaults in parameter order from dynamic
 * slots. Only rest and arguments need the actual argument count. */
static bool ta_tree_direct_parameters(const ta_function *callee)
{
    if (ta_plain_parameters(callee)) return true;
    if (callee->rest_parameter || callee->names_arguments) return false;
    for (uint32_t index = 0; index < callee->parameter_count; ++index) {
        const ta_parameter_form *form = &callee->parameter_forms[index];
        if ((form->initializer || form->pattern) && callee->parameter_types[index] != TA_DYNAMIC) return false;
    }
    return true;
}

/* The typed entry takes every parameter in order, of its type or boxable into a dynamic one.
 * Omitted trailing arguments arrive as undefined, just as explicit undefined arguments do. */
uint8_t ta_ir_call_refusal(const ta_ir *ir, const ta_function *callee, ta_ir_children values)
{
    if (callee->callable_kind >= TA_JS_CLASS) return TA_CLASS_CALL;
    if (callee->generator || callee->async) return TA_SUSPENDING;
    if (callee->parameter_count > TA_MAX_PARAMETERS || values.count > callee->parameter_count) return TA_ARITY;
    if (!ta_tree_direct_parameters(callee)) return values.count == callee->parameter_count ? TA_PARAMETER_FORM : TA_ARITY;
    for (uint32_t index = 0; index < callee->parameter_count; ++index) {
        uint8_t want = callee->parameter_types[index];
        uint8_t type = index < values.count ? ir->nodes[values.nodes[index]].type : TA_DYNAMIC;
        if (type != want && !(want == TA_DYNAMIC && ta_tree_operand(type))) return TA_ARGUMENT_TYPE;
    }
    return TA_DIRECT;
}

/* A call of a const or let function lifted to a definition, or of a local or module alias whose
 * callable identity is carried, reads the name first, for its dead zone, as the call would read
 * its callee before the arguments: the read, dropped, then the call. A linked import of an
 * exported const (or its stable alias) reads its exporting binding the same way, before the
 * arguments; a hoisted function export needs no read. Any other call as it is; 0 stays 0. */
static uint32_t ta_tree_callee_zone(ta_tree_lowering *lowering, uint32_t call)
{
    if (call == 0) return 0;
    const ta_tree_frame *chain = ta_tree_frame_at(lowering, lowering->frame_count - 2);
    tinyparse_tree_cursor_storage head = chain->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return call;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&head));
    uint32_t binding = reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
    if (binding == TA_RESOLVE_NONE) return call;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    bool check;
    if (entry->kind == TA_BIND_IMPORT && resolved->scopes[entry->scope].kind == TA_SCOPE_MODULE)
        check = ta_module_name(lowering->program, lowering->place->source_index, entry->name) != NULL;
    else
        check = (entry->lifted != 0 || entry->alias != TA_RESOLVE_NONE) && entry->kind != TA_BIND_FUNCTION;
    if (!check) return call;
    uint32_t read = ta_tree_read(lowering, &head);
    if (read == 0) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t body[2] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = read}), call};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[call].type, .body = {body, 2}});
}

static bool ta_tree_guardable_type(uint8_t type)
{
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_STRING || type == TA_ARRAY ||
           type == TA_SET || type == TA_MAP || type == TA_WEAK_MAP || type == TA_WEAK_SET || type == TA_WEAK_REF;
}

/* Only a stable ordinary function's explicit annotation contracts its call's result. An async or
 * generator entry returns its promise or iterator instead. A lifted definition is marked rebound
 * only so no name finds it; a caller that proved the definition still knows its result. */
static uint8_t ta_tree_call_contract(const ta_function *callee)
{
    if (callee->generator || callee->async) return 0;
    uint8_t contract = callee->result_contract;
    return contract == TA_NUMBER || contract == TA_BOOLEAN || contract == TA_STRING ? contract : 0;
}

static uint32_t ta_tree_unbox_guarded(ta_ir *ir, uint32_t value, uint8_t want)
{
    return ta_ir_unary(ir, (ta_ir_unary_fields){
        .opcode = want == TA_NUMBER ? TA_IR_OP_F64_REINTERPRET_I64 : TA_IR_OP_I32_WRAP_I64,
        .type = want,
        .operand = value,
    });
}

typedef struct {
    uint32_t definition;
    uint32_t site;
} ta_tree_guarded_site;

/* Required annotated scalars assert their contracts after every argument has been evaluated, then
 * call the typed entry without retrying or boxing its result. Other predictions keep their tag
 * guard and generic fallback; an explicit scalar result contracts both arms without boxing the
 * fast result, so subsequent operations retain its representation. */
static uint32_t ta_tree_guarded_call(ta_tree_lowering *lowering, const ta_tree_guarded_site *call, ta_ir_children values)
{
    ta_program *program = lowering->program;
    const ta_function *callee = &program->functions[call->definition];
    ta_ir *ir = &lowering->ir;
    if (values.count == 0 || values.count != callee->parameter_count || values.count > program->arity ||
        program->arity + 3 > TA_MAX_OPERANDS || !ta_tree_direct_parameters(callee) || callee->generator || callee->async ||
        (callee->infer_result && !ta_function_written(callee)))
        return 0;
    if (!ta_tree_operand(callee->result_type) && callee->result_type != TA_VOID) return 0;
    bool guarded = false, contracts = true, destructures = false;
    for (uint32_t index = 0; index < values.count; ++index) {
        if (callee->parameter_forms && callee->parameter_forms[index].initializer) return 0;
        if (callee->parameter_forms && callee->parameter_forms[index].pattern) destructures = true;
        uint8_t got = ir->nodes[values.nodes[index]].type, want = callee->parameter_types[index];
        if (!ta_tree_operand(got)) return 0;
        if (got == want || want == TA_DYNAMIC) continue;
        if (got == TA_DYNAMIC && ta_tree_guardable_type(want) &&
            (index >= 32u || (callee->inferred_parameters & (1u << index)) == 0)) {
            guarded = true;
            /* ta_read_parameter makes optional/default/rest/pattern formals dynamic, and marks
             * unannotated numeric predictions in inferred_parameters. A remaining scalar lane
             * with no inferred bit is therefore an explicit, required annotation, not a guess. */
            /* A failed tag check must let earlier patterns run their getters and defaults
             * before the generic entry asserts this contract. */
            contracts = contracts && !destructures && (want == TA_NUMBER || want == TA_BOOLEAN || want == TA_STRING);
            continue;
        }
        return 0;
    }
    if (!guarded || (!contracts && !ta_address_definition(lowering->body, call->definition))) return 0;

    uint32_t temporaries[TA_MAX_OPERANDS];
    uint8_t got_types[TA_MAX_OPERANDS];
    uint32_t steps[TA_MAX_OPERANDS + 1];
    for (uint32_t index = 0; index < values.count; ++index) {
        got_types[index] = ir->nodes[values.nodes[index]].type;
        temporaries[index] = ta_tree_temporary(lowering, got_types[index]);
        if (temporaries[index] == UINT32_MAX) return 0;
        steps[index] = ta_ir_local_set(ir, (ta_ir_local_set_fields){
            .local = temporaries[index], .variable = got_types[index], .value = values.nodes[index]});
    }

    uint32_t condition = 0;
    uint32_t fast_arguments[TA_MAX_OPERANDS];
    uint32_t slow_arguments[TA_MAX_OPERANDS + 3];
    if (!contracts) {
        slow_arguments[0] = ta_tree_undefined(ir);
        slow_arguments[1] = ta_ir_box(ir, ta_tree_definition_function(lowering, call->definition, call->site), call->site);
    }
    for (uint32_t index = 0; index < values.count; ++index) {
        uint8_t got = got_types[index], want = callee->parameter_types[index];
        uint32_t read_fast = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = temporaries[index], .type = got});
        if (contracts) {
            fast_arguments[index] = got == want || want == TA_DYNAMIC ? read_fast :
                ta_tree_assert_scalar(lowering, read_fast, want);
            if (fast_arguments[index] == 0) return 0;
            continue;
        }
        uint32_t read_slow = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = temporaries[index], .type = got});
        if (got == TA_DYNAMIC && want != TA_DYNAMIC) {
            uint32_t check = ta_ir_tag_guard(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){
                .local = temporaries[index], .type = TA_DYNAMIC}), want);
            condition = condition == 0 ? check : ta_ir_binary(ir, (ta_ir_binary_fields){
                .opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN, .left = condition, .right = check});
            fast_arguments[index] = ta_tree_unbox_guarded(ir, read_fast, want);
        } else {
            fast_arguments[index] = read_fast;
        }
        slow_arguments[2 + index] = got == TA_DYNAMIC ? read_slow : ta_ir_box(ir, read_slow, call->site);
    }
    uint32_t fast_call = ta_tree_inline_call(lowering, callee, (ta_tree_inline_site){{fast_arguments, values.count}, call->site});
    if (lowering->ir.failed) return 0;
    if (fast_call == 0) {
        for (uint32_t index = 0; index < values.count; ++index)
            if (ir->nodes[fast_arguments[index]].type != callee->parameter_types[index])
                fast_arguments[index] = ta_ir_box(ir, fast_arguments[index], call->site);
        fast_call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = call->definition, .type = callee->result_type, .site = call->site,
            .arguments = {fast_arguments, values.count}});
    }
    uint8_t result_contract = ta_tree_call_contract(callee);
    if (result_contract) {
        fast_call = ta_tree_assert_scalar(lowering, fast_call, result_contract);
        if (fast_call == 0) return 0;
    }
    if (contracts) {
        steps[values.count] = fast_call;
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[fast_call].type,
            .body = {steps, values.count + 1}});
    }
    if (!result_contract && ir->nodes[fast_call].type != TA_DYNAMIC) fast_call = ta_ir_box(ir, fast_call, call->site);
    uint32_t slow_call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .site = call->site,
        .arguments = {slow_arguments, values.count + 2}});
    if (result_contract) {
        slow_call = ta_tree_assert_scalar(lowering, slow_call, result_contract);
        if (slow_call == 0) return 0;
    }
    uint8_t result_type = result_contract ? result_contract : TA_DYNAMIC;
    steps[values.count] = ta_ir_if(ir, (ta_ir_if_fields){
        .type = result_type,
        .site = call->site,
        .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&fast_call, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&slow_call, 1}}),
    });
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = result_type, .body = {steps, values.count + 1}});
}

/* A call whose callee definition is proven: a bare call carries undefined as its receiver and
 * the definition's function value as its callee; a member call carries the evaluated receiver
 * and property read. One selector chooses direct, inline, guarded, or dynamic dispatch. */
typedef struct {
    const ta_tree_frame *frame;
    uint32_t definition;
    uint32_t receiver, callee;
    ta_ir_children arguments; /* Unboxed argument values, in source order. */
    uint32_t site, dispatch_site;
    uint32_t closure;
    uint32_t call; /* Resolved call index in the caller's source, or TA_RESOLVE_NONE. */
    bool member, optional;
} ta_tree_call_selection;

typedef struct {
    uint32_t count;
    const ta_image_layout *layout;
    const ta_ts_summary *shape; /* A forwarded split record parameter's fields, in shape order. */
    uint32_t values[TA_LITERAL_FIELDS];
} ta_tree_spec_literal;

static bool ta_tree_spec_literal_read(ta_tree_lowering *lowering, uint32_t node, ta_tree_spec_literal *out)
{
    const ta_ir *ir = &lowering->ir;
    if (node == 0 || node >= ir->count || ir->nodes[node].kind != TA_IR_CALL_INTRINSIC ||
        ir->nodes[node].type != TA_RECORD || ir->nodes[node].index < TA_ALL_INTRINSICS ||
        ir->nodes[node].index >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return false;
    uint32_t count = ir->nodes[node].index - TA_ALL_INTRINSICS + 1;
    uint32_t descriptor = ir->nodes[node].first;
    if (descriptor == 0 || ir->nodes[descriptor].kind != TA_IR_I32_CONST) return false;
    const ta_image_layout *layout = lowering->program->layouts;
    while (layout != NULL && layout->index != (uint32_t)ir->nodes[descriptor].bits) layout = layout->previous;
    if (layout == NULL || layout->count != count) return false;
    uint32_t value = ir->nodes[descriptor].next;
    for (uint32_t at = 0; at < count; ++at) {
        if (value == 0) return false;
        out->values[at] = value;
        value = ir->nodes[value].next;
    }
    if (value != 0) return false;
    out->count = count;
    out->layout = layout;
    out->shape = NULL;
    return true;
}

typedef struct {
    const ta_tree_lowering *lowering;
    const ta_tree_spec_literal *literal;
    const ta_ts_summary *shape;
    uint32_t field;
} ta_tree_spec_literal_field_query;

/* The literal ordinal holding the target shape's field: a record literal's layout ordinal, or a
 * forwarded split record parameter's field ordinal when the shapes agree. */
static bool ta_tree_spec_literal_field(const ta_tree_spec_literal_field_query *query, uint32_t *ordinal)
{
    const ta_tree_spec_literal *literal = query->literal;
    if (literal->shape != NULL) {
        const ta_ts_field *want = &query->shape->fields[query->field];
        for (uint32_t at = 0; at < literal->shape->count; ++at) {
            const ta_ts_field *have = &literal->shape->fields[at];
            if (!ta_resolve_same_name(have->name, want->name)) continue;
            if (have->type != want->type || have->optional != want->optional || have->parameter != want->parameter)
                return false;
            *ordinal = at;
            return true;
        }
        return false;
    }
    return ta_specialization_layout_field(&(ta_specialization_field_query){query->lowering->program,
        literal->layout, query->shape->fields[query->field].name}, ordinal);
}

static bool ta_tree_spec_shape_equal(const ta_ts_summary *left, const ta_ts_summary *right)
{
    if (left == right) return true;
    if (left == NULL || right == NULL || left->kind != right->kind || left->count != right->count) return false;
    for (uint32_t f = 0; f < left->count; ++f) {
        const ta_ts_field *a = &left->fields[f], *b = &right->fields[f];
        if (!ta_resolve_same_name(a->name, b->name) || a->type != b->type || a->optional != b->optional ||
            a->parameter != b->parameter) return false;
    }
    return true;
}

/* A variant body's reference to one of its own split record source parameters: the source slot
 * holds undefined and the values live in the hidden field slots. */
static bool ta_tree_specialized_source_record(const ta_tree_lowering *lowering, uint32_t node, uint32_t *slot)
{
    const ta_function *function = lowering->body->function;
    const ta_specialization_variant *spec = function->specialization;
    const ta_ir *ir = &lowering->ir;
    if (spec == NULL || node == 0 || node >= ir->count) return false;
    const ta_ir_node *entry = &ir->nodes[node];
    if (entry->kind != TA_IR_LOCAL_GET || entry->type != TA_DYNAMIC ||
        entry->index >= spec->source_parameter_count || entry->index >= function->parameter_count ||
        spec->record_shapes[entry->index] == NULL) return false;
    *slot = entry->index;
    return true;
}

static ta_tree_private_record *ta_tree_private_record_new(ta_tree_lowering *lowering)
{
    if (lowering->private_record_count == lowering->private_record_capacity) {
        ta_tree_private_record *grown = ta_tree_grow_table(lowering,
            (ta_tree_growth){lowering->private_records, lowering->private_record_count,
                &lowering->private_record_capacity, sizeof *grown});
        if (grown == NULL) return NULL;
        lowering->private_records = grown;
    }
    ta_tree_private_record *entry = &lowering->private_records[lowering->private_record_count++];
    *entry = (ta_tree_private_record){0};
    return entry;
}

static const ta_tree_private_record *ta_tree_private_record_at(const ta_tree_lowering *lowering, uint32_t node)
{
    const ta_ir *ir = &lowering->ir;
    if (node == 0 || node >= ir->count || ir->nodes[node].kind != TA_IR_LOCAL_GET) return NULL;
    uint32_t slot = ir->nodes[node].index, binding = TA_RESOLVE_NONE;
    for (uint32_t local = 0; local < lowering->local_count; ++local)
        if (lowering->locals[local].slot == slot) {
            binding = lowering->locals[local].binding;
            break;
        }
    if (binding == TA_RESOLVE_NONE) return NULL;
    /* A slot freed by a closed block may hold a later private record of the same type. */
    for (uint32_t at = lowering->private_record_count; at-- > 0;)
        if (lowering->private_records[at].slot == slot && lowering->private_records[at].binding == binding)
            return &lowering->private_records[at];
    return NULL;
}

typedef struct {
    const ta_image_layout *layout;
    const uint32_t *slots;
    const uint8_t *types;
    uint32_t count, site;
} ta_tree_record_literal_request;

/* A record literal rebuilt from scalar field locals in layout order: the fallback when a
 * specialized plan declines and an ordinary call needs the record value. */
static uint32_t ta_tree_record_literal(ta_tree_lowering *lowering, const ta_tree_record_literal_request *request)
{
    ta_ir *ir = &lowering->ir;
    const ta_image_layout *layout = request->layout;
    uint32_t count = request->count;
    if (layout == NULL || layout->count != count || count == 0 || count > TA_LITERAL_FIELDS) return 0;
    uint32_t arguments[TA_LITERAL_FIELDS + 1];
    arguments[0] = ta_tree_word(ir, (int32_t)layout->index);
    for (uint32_t ordinal = 0; ordinal < count; ++ordinal) {
        arguments[1 + ordinal] = ta_ir_local_get(ir, (ta_ir_local_get_fields){
            .local = request->slots[ordinal], .type = request->types[ordinal]});
        if (arguments[1 + ordinal] == 0) return 0;
    }
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_ALL_INTRINSICS + count - 1,
        .type = TA_RECORD, .site = request->site, .arguments = {arguments, count + 1}});
}

static uint32_t ta_tree_private_record_materialize(ta_tree_lowering *lowering,
    const ta_tree_private_record *record, uint32_t site)
{
    if (record == NULL) return 0;
    return ta_tree_record_literal(lowering, &(ta_tree_record_literal_request){record->layout, record->fields,
        record->types, record->count, site});
}

/* The image layout for a split record parameter's shape, in the shape's field order: shared by
 * materializing a forwarded source parameter and any later consumer that needs a record value. */
static const ta_image_layout *ta_tree_shape_layout(ta_tree_lowering *lowering, const ta_ts_summary *shape)
{
    ta_program *program = lowering->program;
    if (program->linked || shape == NULL || shape->kind != TA_TS_SUMMARY_FIELDS ||
        shape->count == 0 || shape->count > TA_LITERAL_FIELDS) return NULL;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t references[TA_LITERAL_FIELDS], hash = 2166136261u, fields = shape->count;
    for (uint32_t field = 0; field < fields; ++field) {
        ta_literal literal = {.kind = TA_WORD, .text = shape->fields[field].name};
        if (literal.text.length == 0 ||
            !ta_intern_string((ta_emitter){lowering->place, lowering->body},
                (ta_string_request){.literal = literal, .decoded_units = &names[field]}, &references[field]) ||
            !ta_image_field_name(names[field])) return NULL;
        hash = (hash ^ (uint32_t)names[field].length) * 16777619u;
        for (size_t unit = 0; unit < names[field].length; ++unit)
            hash = (hash ^ names[field].data[unit]) * 16777619u;
    }
    const ta_image_layout **bucket = &program->layout_buckets[hash % 64];
    ta_bytes data = {program->data.data, program->data.length};
    for (const ta_image_layout *layout = *bucket; layout; layout = layout->bucket_next) {
        if (layout->hash != hash || layout->count != fields) continue;
        uint32_t field = 0;
        for (; field < fields; ++field) {
            ta_bytes previous;
            if (layout->names[field] != references[field] &&
                (!ta_literal_utf16_at(data, layout->names[field], &previous) || !ta_equal(previous, names[field]))) break;
        }
        if (field == fields) return layout;
    }
    size_t bytes = fields * sizeof *references;
    ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + bytes, _Alignof(ta_image_layout));
    if (layout == NULL) return NULL;
    layout->previous = program->layouts;
    layout->index = layout->previous ? layout->previous->index + 1 : 0;
    layout->hash = hash;
    layout->bucket_next = *bucket;
    layout->count = fields;
    ta_copy(layout->names, references, bytes);
    *bucket = layout;
    program->layouts = layout;
    return layout;
}

typedef struct {
    const ta_specialization_variant *spec;
    uint32_t slot, site;
} ta_tree_source_record_request;

static uint32_t ta_tree_source_record_materialize(ta_tree_lowering *lowering,
    const ta_tree_source_record_request *request)
{
    const ta_specialization_variant *spec = request->spec;
    uint32_t slot = request->slot;
    if (spec == NULL || slot >= spec->source_parameter_count) return 0;
    const ta_ts_summary *shape = spec->record_shapes[slot];
    uint32_t base = spec->record_bases[slot];
    if (shape == NULL || base == TA_SPECIALIZATION_NO_SLOT || base + shape->count > spec->parameter_count) return 0;
    const ta_image_layout *layout = ta_tree_shape_layout(lowering, shape);
    if (layout == NULL) return 0;
    uint32_t slots[TA_LITERAL_FIELDS];
    uint8_t types[TA_LITERAL_FIELDS];
    for (uint32_t field = 0; field < shape->count; ++field) {
        slots[field] = base + field;
        types[field] = spec->parameter_types[base + field];
    }
    return ta_tree_record_literal(lowering, &(ta_tree_record_literal_request){layout, slots, types,
        shape->count, request->site});
}

/* Materialize record values a specialized plan declined to split: private record locals and a
 * variant's forwarded source record parameters. */
static bool ta_tree_materialize_record_arguments(ta_tree_lowering *lowering, const ta_tree_call_selection *call)
{
    uint32_t base = call->frame->values;
    for (uint32_t p = 0; p < call->arguments.count; ++p) {
        uint32_t node = lowering->values[base + p];
        const ta_tree_private_record *private_record = ta_tree_private_record_at(lowering, node);
        if (private_record != NULL) {
            uint32_t made = ta_tree_private_record_materialize(lowering, private_record, call->site);
            if (made == 0) return false;
            lowering->values[base + p] = made;
            continue;
        }
        uint32_t slot = UINT32_MAX;
        if (!ta_tree_specialized_source_record(lowering, node, &slot)) continue;
        uint32_t made = ta_tree_source_record_materialize(lowering, &(ta_tree_source_record_request){
            lowering->body->function->specialization, slot, call->site});
        if (made == 0) return false;
        lowering->values[base + p] = made;
    }
    return true;
}

typedef struct {
    const ta_tree_lowering *lowering;
    uint32_t call, argument;
} ta_tree_record_use_query;

typedef struct {
    const ta_call_specialization *plan;
    const ta_function *variant;
    const ta_specialization_variant *spec;
    uint32_t argument;
} ta_tree_record_use;

/* The specialization plan a resolved call selects, keyed by its linked definition, and whether
 * source argument ordinal is a split record parameter of that variant. Mirrors the call
 * selector's member receiver-independence and by-list refusals. */
static bool ta_tree_record_use_for(const ta_tree_record_use_query *query, ta_tree_record_use *use)
{
    const ta_tree_lowering *lowering = query->lowering;
    const ta_program *program = lowering->program;
    const ta_resolved_source *resolved = lowering->resolved;
    if (resolved == NULL || query->call >= resolved->call_count) return false;
    const ta_resolved_call *edge = &resolved->calls[query->call];
    if (edge->function != lowering->function || edge->construct || edge->optional || edge->tagged ||
        edge->direct_eval || edge->spread || edge->argument_count > program->arity ||
        query->argument >= edge->argument_count || edge->definition >= program->definitions) return false;
    if (edge->first != edge->end &&
        (edge->end <= edge->first || edge->end > resolved->step_count ||
         !ta_call_receiver_independent(program, edge->definition))) return false;
    const ta_call_specialization *plan = ta_call_specialization_for(&(ta_call_specialization_request){
        program, lowering->place->source_index, query->call, edge->definition});
    if (plan == NULL || (plan->flags & TA_SPECIALIZATION_RECORD) == 0 || plan->variant >= program->function_count)
        return false;
    const ta_function *variant = &program->functions[plan->variant];
    const ta_specialization_variant *spec = variant->specialization;
    if (spec == NULL || query->argument >= spec->source_parameter_count) return false;
    if (!ta_tree_result_compatible(lowering, plan, variant)) return false;
    if (!(plan->flags & TA_SPECIALIZATION_CALLBACK) && edge->argument_count > spec->source_parameter_count)
        return false;
    const ta_ts_summary *shape = spec->record_shapes[query->argument];
    uint32_t base = spec->record_bases[query->argument];
    if (shape == NULL || base == TA_SPECIALIZATION_NO_SLOT || base + shape->count > spec->parameter_count) return false;
    *use = (ta_tree_record_use){plan, variant, spec, query->argument};
    return true;
}

typedef struct {
    const ta_tree_lowering *lowering;
    const ta_specialization_variant *spec;
    uint32_t argument;
    const ta_tree_spec_literal *literal;
} ta_tree_record_fit_query;

/* Whether a record literal matches the split shape at argument: field mapping, used fields and
 * scalar lanes. Shared by private local eligibility and the joint specialized call lowering. */
static bool ta_tree_record_fit(const ta_tree_record_fit_query *query, uint32_t *summary_to_literal)
{
    const ta_tree_lowering *lowering = query->lowering;
    const ta_specialization_variant *spec = query->spec;
    uint32_t argument = query->argument;
    const ta_tree_spec_literal *literal = query->literal;
    const ta_ts_summary *shape = spec->record_shapes[argument];
    uint32_t base = spec->record_bases[argument];
    if (shape == NULL || base == TA_SPECIALIZATION_NO_SLOT || base + shape->count > spec->parameter_count ||
        shape->count > TA_LITERAL_FIELDS || literal->count > TA_LITERAL_FIELDS) return false;
    uint32_t mapping[TA_LITERAL_FIELDS];
    for (uint32_t f = 0; f < shape->count; ++f) {
        uint32_t ordinal = 0;
        mapping[f] = ta_tree_spec_literal_field(&(ta_tree_spec_literal_field_query){
            lowering, literal, shape, f}, &ordinal) ? ordinal : UINT32_MAX;
    }
    for (uint32_t ordinal = 0; ordinal < literal->count; ++ordinal) {
        uint32_t value = literal->values[ordinal];
        if (value == 0 || value >= lowering->ir.count || lowering->ir.nodes[value].type == TA_IR_NEVER) return false;
        bool mapped = false;
        for (uint32_t f = 0; f < shape->count && !mapped; ++f) mapped = mapping[f] == ordinal;
        if (!mapped) return false;
    }
    for (uint32_t f = 0; f < shape->count; ++f)
        if (mapping[f] == UINT32_MAX && (spec->record_used[argument] & (1u << f)) != 0) return false;
    for (uint32_t f = 0; f < shape->count; ++f) {
        uint8_t lane = spec->parameter_types[base + f];
        if (lane != TA_NUMBER && lane != TA_BOOLEAN) continue;
        uint32_t ordinal = mapping[f];
        if (ordinal == UINT32_MAX || ordinal >= literal->count) return false;
        uint8_t type = lowering->ir.nodes[literal->values[ordinal]].type;
        if (type == TA_VOID) type = TA_DYNAMIC;
        if (type != lane) return false;
    }
    if (summary_to_literal != NULL)
        for (uint32_t f = 0; f < shape->count; ++f) summary_to_literal[f] = mapping[f];
    return true;
}

typedef struct {
    const ta_tree_lowering *lowering;
    uint32_t call, argument;
    const ta_tree_spec_literal *literal;
} ta_tree_private_call_query;

/* A private record local reference is eligible when the call's selected plan splits the record
 * parameter at this argument ordinal and the literal fits that split shape. */
static bool ta_tree_private_call_compatible(ta_tree_private_call_query query)
{
    ta_tree_record_use use;
    if (!ta_tree_record_use_for(&(ta_tree_record_use_query){query.lowering, query.call, query.argument}, &use))
        return false;
    return ta_tree_record_fit(&(ta_tree_record_fit_query){query.lowering, use.spec, use.argument, query.literal}, NULL);
}

/* The record literal of a stable const/let local whose every reference is a specialized call
 * argument: the field values move into persistent scalar locals at the declaration, preserving
 * evaluation order and removing the record allocation. */
uint32_t ta_tree_private_record_begin(ta_tree_private_record_request request)
{
    ta_tree_lowering *lowering = request.lowering;
    ta_ir *ir = &lowering->ir;
    if (lowering->function == TA_RESOLVE_NONE || lowering->resolved == NULL ||
        request.binding == TA_RESOLVE_NONE || request.binding >= lowering->resolved->binding_count) return 0;
    const ta_resolved_source *resolved = lowering->resolved;
    const ta_resolved_binding *binding = &resolved->bindings[request.binding];
    if ((binding->kind != TA_BIND_CONST && binding->kind != TA_BIND_LET) ||
        binding->captured || binding->assigned || binding->redeclared || binding->pattern || binding->for_head ||
        binding->initializer_end == 0) return 0;
    const ta_resolved_scope *scope = &resolved->scopes[binding->scope];
    if (scope->kind == TA_SCOPE_MODULE || scope->function != lowering->function ||
        (scope->kind != TA_SCOPE_FUNCTION &&
         !(scope->kind == TA_SCOPE_BLOCK && scope->symbol == TA_GRAMMAR_statement_block))) return 0;
    ta_tree_spec_literal literal;
    if (!ta_tree_spec_literal_read(lowering, request.literal, &literal) || literal.count == 0) return 0;
    uint8_t types[TA_LITERAL_FIELDS];
    for (uint32_t ordinal = 0; ordinal < literal.count; ++ordinal) {
        uint8_t type = ir->nodes[literal.values[ordinal]].type;
        if (type == TA_IR_NEVER) return 0;
        if (type == TA_VOID) type = TA_DYNAMIC;
        types[ordinal] = type;
    }
    uint32_t references = 0;
    for (uint32_t r = 0; r < resolved->reference_count; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->binding != request.binding) continue;
        if (reference->function != lowering->function || !reference->after_initializer) return 0;
        if (!ta_tree_private_call_compatible((ta_tree_private_call_query){lowering, reference->call,
                reference->argument, &literal})) return 0;
        ++references;
    }
    if (references == 0) return 0;
    ta_tree_private_record *record = ta_tree_private_record_new(lowering);
    if (record == NULL) return 0;
    record->binding = request.binding;
    record->slot = UINT32_MAX;
    record->count = literal.count;
    record->layout = literal.layout;
    for (uint32_t ordinal = 0; ordinal < literal.count; ++ordinal) {
        uint8_t type = types[ordinal];
        uint32_t slot = ta_tree_slot(lowering, type);
        if (slot == UINT32_MAX ||
            !ta_tree_add_entry(lowering, (ta_tree_local){.binding = TA_RESOLVE_NONE, .slot = slot, .type = type})) return 0;
        record->fields[ordinal] = slot;
        record->types[ordinal] = type;
    }
    uint32_t literal_node = request.literal;
    for (uint32_t child = ir->nodes[literal_node].first; child != 0;) {
        uint32_t next = ir->nodes[child].next;
        ir->nodes[child].parent = 0;
        ir->nodes[child].next = 0;
        child = next;
    }
    ir->nodes[literal_node].first = ir->nodes[literal_node].last = 0;
    uint32_t steps[TA_LITERAL_FIELDS + 1];
    for (uint32_t ordinal = 0; ordinal < literal.count; ++ordinal) {
        uint32_t value = literal.values[ordinal];
        uint8_t type = types[ordinal];
        if (ir->nodes[value].type == TA_VOID) {
            value = ta_ir_box(ir, value, ir->nodes[value].site);
            if (value == 0) return 0;
        }
        steps[ordinal] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = record->fields[ordinal],
            .variable = type, .value = value});
        if (steps[ordinal] == 0) return 0;
    }
    steps[literal.count] = ta_tree_undefined(ir);
    if (steps[literal.count] == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, literal.count + 1}});
}

void ta_tree_private_record_attach(ta_tree_lowering *lowering, uint32_t binding)
{
    for (uint32_t at = 0; at < lowering->private_record_count; ++at) {
        ta_tree_private_record *record = &lowering->private_records[at];
        if (record->binding != binding || record->slot != UINT32_MAX) continue;
        for (uint32_t local = 0; local < lowering->local_count; ++local)
            if (lowering->locals[local].binding == binding) {
                record->slot = lowering->locals[local].slot;
                return;
            }
        lowering->ir.failed = true;
        return;
    }
}

typedef struct {
    ta_tree_spec_literal literal;
    uint32_t summary_to_literal[TA_LITERAL_FIELDS];
} ta_tree_spec_record_arg;

static uint32_t ta_tree_specialized_call_plan(ta_tree_lowering *lowering,
    const ta_tree_call_selection *call, const ta_call_specialization *plan);

static uint32_t ta_tree_joint_decline(ta_tree_lowering *lowering, const ta_tree_call_selection *call,
                                      const ta_specialization_variant *spec)
{
    if (spec->callbacks != NULL && spec->callback_count != 0) {
        bool joint = false;
        for (uint32_t p = 0; p < spec->source_parameter_count && !joint; ++p)
            joint = spec->record_shapes[p] != NULL;
        if (joint && spec->callback_only < lowering->program->function_count &&
            lowering->program->functions[spec->callback_only].result_shape == NULL) {
            const ta_function *callback_only = &lowering->program->functions[spec->callback_only];
            const ta_specialization_variant *callback_spec = callback_only->specialization;
            if (callback_spec != NULL) {
                if (!ta_tree_materialize_record_arguments(lowering, call)) return 0;
                ta_call_specialization retry = {.callbacks = callback_spec->callbacks,
                    .callback_count = callback_spec->callback_count, .target = call->definition,
                    .variant = spec->callback_only, .flags = TA_SPECIALIZATION_CALLBACK};
                return ta_tree_specialized_call_plan(lowering, call, &retry);
            }
        }
    }
    if (spec->callbacks != NULL)
        for (uint32_t index = 0; index < spec->callback_count; ++index)
            if (!ta_tree_callback_fallback(lowering, call->frame, &spec->callbacks[index])) return 0;
    return 0;
}

/* A call inside a specialized helper variant that forwards the variant's own callback formal to
 * a callee: the matching callee variant shares the arrow closure and captures. */
static const ta_call_specialization *ta_tree_forwarded_plan(ta_tree_lowering *lowering,
    const ta_tree_call_selection *call, ta_call_specialization *storage)
{
    if (call->call == TA_RESOLVE_NONE) return NULL;
    const ta_specialization_variant *variant = ta_specialization_forwarded(
        &(ta_specialization_forward_request){lowering->program, lowering->body->function, call->call, call->definition});
    if (variant == NULL || variant->definition >= lowering->program->function_count) return NULL;
    const ta_function *callee = &lowering->program->functions[variant->definition];
    bool result = callee->result_shape != NULL;
    ta_result_consumer consumer = {0};
    if (result) {
        const ta_ir_result_shape *caller = lowering->body->function->result_shape;
        if (caller == NULL || caller->count != callee->result_shape->count) return NULL;
        for (uint32_t at = 0; at < caller->count; ++at)
            if (caller->types[at] != callee->result_shape->types[at]) return NULL;
        consumer.consumer = TA_SPECIALIZATION_CONSUMER_RETURN;
        consumer.consumed = callee->result_shape->count;
        for (uint32_t at = 0; at < consumer.consumed; ++at) consumer.fields[at] = (uint8_t)at;
    }
    uint8_t flags = 0;
    if (variant->callback_count != 0) flags |= TA_SPECIALIZATION_CALLBACK;
    if (result) flags |= TA_SPECIALIZATION_RESULT;
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p)
        if (variant->record_shapes[p] != NULL) {
            flags |= TA_SPECIALIZATION_RECORD;
            break;
        }
    *storage = (ta_call_specialization){.callbacks = variant->callbacks, .callback_count = variant->callback_count,
        .result = consumer, .target = call->definition, .variant = variant->definition, .flags = flags};
    return storage;
}

/* Whether a specialized plan may convert a source value of IR type got to the variant lane want:
 * a static type that already matches or a dynamic lane needs nothing; a dynamically sourced value
 * converts through the explicit annotation's runtime guard, while a static mismatch or an
 * inferred parameter declines to the ordinary call instead of asserting. */
static bool ta_tree_spec_convertible(uint8_t got, uint32_t want, bool inferred)
{
    if (got == TA_IR_NEVER || got == TA_F32 || got == TA_I64) return false;
    if (got == TA_VOID) got = TA_DYNAMIC;
    if (got == want || want == TA_DYNAMIC) return true;
    return got == TA_DYNAMIC && !inferred;
}

/* A direct call to a known helper whose call-site plan specializes callbacks, split record
 * parameters, or both. Every argument value is snapshotted once in source order (a plain
 * argument, or each field of a split record literal in literal order), so evaluation order,
 * side effects and throws stay in source order whatever the physical variant lanes are. The
 * physical arguments are then arranged from the snapshot: source slots, record hidden field
 * lanes and presence booleans, then callback environment slots. Every validation and every
 * decline runs before a literal's children are detached and before a callback environment is
 * released, so a refused plan falls back to the ordinary call path with the original arguments
 * intact (rebuilding the closure in place of the callback sentinel). */
static uint32_t ta_tree_specialized_call_plan(ta_tree_lowering *lowering,
    const ta_tree_call_selection *call, const ta_call_specialization *plan)
{
    ta_program *program = lowering->program;
    if (plan == NULL || plan->variant >= program->function_count) return 0;
    bool callback = (plan->flags & TA_SPECIALIZATION_CALLBACK) != 0;
    bool record = (plan->flags & TA_SPECIALIZATION_RECORD) != 0;
    bool result = (plan->flags & TA_SPECIALIZATION_RESULT) != 0 &&
        plan->result.consumer != TA_SPECIALIZATION_CONSUMER_NONE;
    if (!callback && !record && !result) return 0;
    const ta_function *variant = &program->functions[plan->variant];
    const ta_specialization_variant *spec = variant->specialization;
    if (spec == NULL || spec->source_parameter_count > TA_MAX_PARAMETERS) return 0;
    if (callback && (spec->callbacks == NULL || spec->callback_count == 0))
        return ta_tree_joint_decline(lowering, call, spec);
    if (!ta_tree_result_compatible(lowering, plan, variant))
        return result ? ta_tree_joint_decline(lowering, call, spec) : 0;
    uint32_t result_binding = TA_RESOLVE_NONE;
    if (result && plan->result.consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ) {
        result_binding = ta_tree_result_alias(lowering);
        if (result_binding == TA_RESOLVE_NONE) return ta_tree_joint_decline(lowering, call, spec);
    }
    if (!callback && call->arguments.count > spec->source_parameter_count) return 0;
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = call->arguments;
    uint32_t inferred = spec->source < program->function_count ? program->functions[spec->source].inferred_parameters : 0;
    ta_tree_spec_record_arg records[TA_MAX_PARAMETERS];
    bool present[TA_MAX_PARAMETERS] = {0}, split[TA_MAX_PARAMETERS] = {0}, inline_literal[TA_MAX_PARAMETERS] = {0};
    for (uint32_t p = 0; p < spec->source_parameter_count; ++p) {
        present[p] = p < values.count;
        split[p] = spec->record_shapes[p] != NULL;
        if (split[p]) {
            const ta_ts_summary *shape = spec->record_shapes[p];
            uint32_t base = spec->record_bases[p];
            if (base == TA_SPECIALIZATION_NO_SLOT || base + shape->count > spec->parameter_count)
                return ta_tree_joint_decline(lowering, call, spec);
            for (uint32_t f = 0; f < shape->count; ++f) records[p].summary_to_literal[f] = UINT32_MAX;
            if (!present[p]) {
                if (!spec->record_optional[p] || spec->record_needs_present[p])
                    return ta_tree_joint_decline(lowering, call, spec);
                continue;
            }
            if (ta_tree_spec_literal_read(lowering, values.nodes[p], &records[p].literal)) {
                inline_literal[p] = true;
            } else {
                const ta_tree_private_record *private_record = ta_tree_private_record_at(lowering, values.nodes[p]);
                if (private_record != NULL) {
                    ta_tree_record_use use;
                    if (!ta_tree_record_use_for(&(ta_tree_record_use_query){lowering, call->call, p}, &use) ||
                        use.plan->variant != plan->variant || use.spec != spec || use.variant != variant)
                        return ta_tree_joint_decline(lowering, call, spec);
                    records[p].literal.count = private_record->count;
                    records[p].literal.layout = private_record->layout;
                    records[p].literal.shape = NULL;
                    for (uint32_t ordinal = 0; ordinal < private_record->count; ++ordinal) {
                        uint32_t value = ta_ir_local_get(ir, (ta_ir_local_get_fields){
                            .local = private_record->fields[ordinal], .type = private_record->types[ordinal]});
                        if (value == 0) return ir->failed ? 0 : ta_tree_joint_decline(lowering, call, spec);
                        records[p].literal.values[ordinal] = value;
                    }
                } else {
                    uint32_t source_slot = UINT32_MAX;
                    const ta_specialization_variant *source_spec = lowering->body->function->specialization;
                    if (source_spec == NULL || !ta_tree_specialized_source_record(lowering, values.nodes[p], &source_slot))
                        return ta_tree_joint_decline(lowering, call, spec);
                    const ta_ts_summary *source_shape = source_spec->record_shapes[source_slot];
                    uint32_t source_base = source_spec->record_bases[source_slot];
                    if (!ta_tree_spec_shape_equal(source_shape, shape) || source_base == TA_SPECIALIZATION_NO_SLOT ||
                        source_shape->count != shape->count || source_base + source_shape->count > source_spec->parameter_count)
                        return ta_tree_joint_decline(lowering, call, spec);
                    records[p].literal.count = shape->count;
                    records[p].literal.layout = NULL;
                    records[p].literal.shape = source_shape;
                    for (uint32_t f = 0; f < shape->count; ++f) {
                        uint32_t value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = source_base + f,
                            .type = source_spec->parameter_types[source_base + f]});
                        if (value == 0) return ta_tree_joint_decline(lowering, call, spec);
                        records[p].literal.values[f] = value;
                    }
                }
            }
            if (!ta_tree_record_fit(&(ta_tree_record_fit_query){lowering, spec, p, &records[p].literal},
                    records[p].summary_to_literal))
                return ta_tree_joint_decline(lowering, call, spec);
            continue;
        }
        uint32_t want = spec->parameter_types[p];
        bool param_inferred = p < 32u && (inferred & (1u << p)) != 0;
        uint8_t got = TA_DYNAMIC;
        if (present[p]) {
            uint32_t value = values.nodes[p];
            if (value == 0 || value >= ir->count) return ta_tree_joint_decline(lowering, call, spec);
            got = (uint8_t)ir->nodes[value].type;
        }
        if (!ta_tree_spec_convertible(got, want, param_inferred))
            return ta_tree_joint_decline(lowering, call, spec);
    }
    uint32_t snapshot_count = 0;
    for (uint32_t p = 0; p < values.count; ++p)
        snapshot_count += p < spec->source_parameter_count && split[p] ? records[p].literal.count : 1;
    if (snapshot_count > TA_ARGUMENT_SNAPSHOT_MAX) return ta_tree_joint_decline(lowering, call, spec);
    const ta_callback_specialization *forwarded[TA_MAX_PARAMETERS] = {0};
    if (callback)
        for (uint32_t index = 0; index < spec->callback_count; ++index) {
            const ta_callback_specialization *specialization = &spec->callbacks[index];
            const ta_tree_callback_env *environment = ta_callback_env_find(lowering, specialization);
            uint32_t base = specialization->environment_base;
            if (base + specialization->capture_count > spec->parameter_count ||
                base + specialization->capture_count > TA_MAX_OPERANDS)
                return ta_tree_joint_decline(lowering, call, spec);
            if (environment == NULL) {
                forwarded[index] = ta_callback_parent_formal(lowering, specialization);
                if (forwarded[index] == NULL ||
                    forwarded[index]->environment_base + specialization->capture_count >
                        lowering->body->function->parameter_count)
                    return ta_tree_joint_decline(lowering, call, spec);
            } else if (environment->count != specialization->capture_count) {
                return ta_tree_joint_decline(lowering, call, spec);
            }
        }
    bool covered[TA_MAX_PARAMETERS] = {0};
    for (uint32_t p = 0; p < spec->source_parameter_count; ++p) {
        covered[p] = true;
        if (!split[p]) continue;
        const ta_ts_summary *shape = spec->record_shapes[p];
        uint32_t base = spec->record_bases[p];
        for (uint32_t f = 0; f < shape->count; ++f) covered[base + f] = true;
        if (spec->record_presence[p] != TA_SPECIALIZATION_NO_SLOT) covered[spec->record_presence[p]] = true;
    }
    if (callback)
        for (uint32_t index = 0; index < spec->callback_count; ++index)
            for (uint32_t capture = 0; capture < spec->callbacks[index].capture_count; ++capture)
                covered[spec->callbacks[index].environment_base + capture] = true;
    for (uint32_t p = 0; p < spec->parameter_count; ++p)
        if (!covered[p]) return ta_tree_joint_decline(lowering, call, spec);
    const ta_function *frame_function = lowering->body->function;
    uint32_t result_count = result ? variant->result_shape->count : 0;
    uint32_t available = TA_MAX_LOCALS - (uint32_t)frame_function->parameter_count - frame_function->local_count;
    if (available < snapshot_count + (uint32_t)spec->parameter_count + 1u + result_count)
        return ta_tree_joint_decline(lowering, call, spec);
    uint32_t preallocated[TA_ARGUMENT_SNAPSHOT_MAX], preallocated_count = 0;
    for (uint32_t p = 0; p < values.count; ++p) {
        if (p < spec->source_parameter_count && split[p]) {
            for (uint32_t ordinal = 0; ordinal < records[p].literal.count; ++ordinal) {
                uint32_t value = records[p].literal.values[ordinal];
                if (value == 0 || value >= ir->count) return ta_tree_joint_decline(lowering, call, spec);
                uint8_t type = ir->nodes[value].type;
                if (type == TA_IR_NEVER || type == TA_F32 || type == TA_I64)
                    return ta_tree_joint_decline(lowering, call, spec);
                uint32_t slot = ta_tree_take_temporary(lowering, type == TA_VOID ? TA_DYNAMIC : type);
                if (slot == UINT32_MAX) return ta_tree_joint_decline(lowering, call, spec);
                preallocated[preallocated_count++] = slot;
            }
            continue;
        }
        uint32_t value = values.nodes[p];
        if (value == 0 || value >= ir->count) return ta_tree_joint_decline(lowering, call, spec);
        uint8_t type = ir->nodes[value].type;
        if (type == TA_IR_NEVER || type == TA_F32 || type == TA_I64)
            return ta_tree_joint_decline(lowering, call, spec);
        uint32_t slot = ta_tree_take_temporary(lowering, type == TA_VOID ? TA_DYNAMIC : type);
        if (slot == UINT32_MAX) return ta_tree_joint_decline(lowering, call, spec);
        preallocated[preallocated_count++] = slot;
    }
    if (preallocated_count != snapshot_count) return ta_tree_joint_decline(lowering, call, spec);
    for (uint32_t p = 0; p < spec->source_parameter_count; ++p) {
        if (!split[p] || !present[p] || !inline_literal[p]) continue;
        uint32_t literal_node = values.nodes[p];
        for (uint32_t child = ir->nodes[literal_node].first; child != 0;) {
            uint32_t next = ir->nodes[child].next;
            ir->nodes[child].parent = 0;
            ir->nodes[child].next = 0;
            child = next;
        }
        ir->nodes[literal_node].first = ir->nodes[literal_node].last = 0;
    }
    ta_argument_snapshot snapshot = {0};
    uint32_t plain_index[TA_MAX_PARAMETERS];
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) plain_index[p] = UINT32_MAX;
    uint32_t preallocated_at = 0;
    for (uint32_t p = 0; p < values.count; ++p) {
        if (p < spec->source_parameter_count && split[p]) {
            for (uint32_t ordinal = 0; ordinal < records[p].literal.count; ++ordinal) {
                uint32_t index = ta_argument_snapshot_add(&(ta_argument_snapshot_request){.lowering = lowering,
                    .snapshot = &snapshot, .value = records[p].literal.values[ordinal],
                    .slot = preallocated[preallocated_at++]});
                if (index == UINT32_MAX) return 0;
                records[p].literal.values[ordinal] = index;
            }
            continue;
        }
        uint32_t index = ta_argument_snapshot_add(&(ta_argument_snapshot_request){.lowering = lowering,
            .snapshot = &snapshot, .value = values.nodes[p], .slot = preallocated[preallocated_at++]});
        if (index == UINT32_MAX) return 0;
        if (p < spec->source_parameter_count) plain_index[p] = index;
    }
    uint32_t arguments[TA_MAX_OPERANDS] = {0};
    for (uint32_t p = 0; p < spec->source_parameter_count; ++p) {
        if (!split[p]) {
            uint32_t value = present[p] ? ta_argument_snapshot_read(&snapshot, lowering, plain_index[p]) :
                ta_tree_undefined(ir);
            uint8_t got = present[p] ? snapshot.types[plain_index[p]] : TA_DYNAMIC;
            if (value == 0) return 0;
            arguments[p] = ta_tree_callback_value(&(ta_callback_value_request){lowering, value, got,
                spec->parameter_types[p], call->site});
            if (arguments[p] == 0) return 0;
            continue;
        }
        const ta_ts_summary *shape = spec->record_shapes[p];
        uint32_t base = spec->record_bases[p];
        arguments[p] = ta_tree_undefined(ir);
        if (arguments[p] == 0) return 0;
        if (spec->record_presence[p] != TA_SPECIALIZATION_NO_SLOT) {
            uint32_t presence = spec->record_presence[p];
            arguments[presence] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = present[p] ? 1 : 0,
                .type = TA_BOOLEAN});
            if (arguments[presence] == 0) return 0;
        }
        for (uint32_t f = 0; f < shape->count; ++f) {
            uint8_t want = spec->parameter_types[base + f];
            uint32_t ordinal = records[p].summary_to_literal[f];
            uint32_t value;
            uint8_t got;
            if (!present[p] || ordinal == UINT32_MAX) {
                value = ta_tree_undefined(ir);
                got = TA_DYNAMIC;
            } else {
                uint32_t index = records[p].literal.values[ordinal];
                value = ta_argument_snapshot_read(&snapshot, lowering, index);
                got = snapshot.types[index];
            }
            if (value == 0) return 0;
            arguments[base + f] = ta_tree_callback_value(&(ta_callback_value_request){lowering, value, got,
                want, call->site});
            if (arguments[base + f] == 0) return 0;
        }
    }
    if (callback) {
        for (uint32_t index = 0; index < spec->callback_count; ++index) {
            const ta_callback_specialization *specialization = &spec->callbacks[index];
            uint32_t base = specialization->environment_base;
            if (forwarded[index] != NULL) {
                for (uint32_t capture = 0; capture < specialization->capture_count; ++capture) {
                    uint32_t slot = forwarded[index]->environment_base + capture;
                    arguments[base + capture] = ta_ir_local_get(ir, (ta_ir_local_get_fields){
                        .local = slot, .type = TA_BOOLEAN});
                    if (arguments[base + capture] == 0) return 0;
                }
                continue;
            }
            const ta_tree_callback_env *environment = ta_callback_env_find(lowering, specialization);
            for (uint32_t capture = 0; capture < specialization->capture_count; ++capture) {
                uint32_t lane = base + capture;
                arguments[lane] = ta_ir_local_get(ir, (ta_ir_local_get_fields){
                    .local = environment->slots[capture], .type = TA_BOOLEAN});
                if (arguments[lane] == 0) return 0;
            }
        }
    }
    uint32_t made;
    if (result) {
        made = ta_tree_result_call(&(ta_tree_result_call_request){lowering, plan, spec,
            {arguments, spec->parameter_count}, &snapshot, call->site, result_binding});
    } else {
        made = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = plan->variant,
            .type = variant->result_type, .site = call->site, .arguments = {arguments, spec->parameter_count}});
        if (made == 0) return 0;
        uint8_t contract = variant->result_contract;
        if (contract == TA_NUMBER || contract == TA_BOOLEAN || contract == TA_STRING) {
            made = ta_tree_assert_scalar(lowering, made, contract);
            if (made == 0) return 0;
        }
        made = ta_argument_snapshot_wrap(&(ta_argument_snapshot_wrap_request){lowering, &snapshot, made, call->site});
    }
    if (made == 0) return 0;
    if (callback)
        for (uint32_t index = 0; index < spec->callback_count; ++index)
            ta_callback_env_release(lowering, &spec->callbacks[index]);
    return made;
}

static uint32_t ta_tree_specialized_call(ta_tree_lowering *lowering, const ta_tree_call_selection *call)
{
    ta_program *program = lowering->program;
    ta_call_specialization forwarded_plan;
    const ta_call_specialization *plan = ta_tree_forwarded_plan(lowering, call, &forwarded_plan);
    if (plan == NULL)
        plan = ta_call_specialization_for(&(ta_call_specialization_request){
            .program = program, .source = lowering->place->source_index, .call = call->call, .target = call->definition});
    return plan == NULL ? 0 : ta_tree_specialized_call_plan(lowering, call, plan);
}

/* Keeps a member call's receiver evaluation and property read before the call or inlined body
 * that follows, dropping their values once the proven definition makes them unnecessary. */
static uint32_t ta_tree_member_effects(ta_tree_lowering *lowering, const ta_tree_call_selection *call, uint32_t result)
{
    if (!call->member || result == 0) return result;
    ta_ir *ir = &lowering->ir;
    if (call->receiver == 0 || call->callee == 0) return 0;
    uint32_t body[3];
    uint32_t count = 0;
    body[count++] = ta_ir_drop(ir, (ta_ir_drop_fields){.value = call->receiver});
    if (call->callee != call->receiver) body[count++] = ta_ir_drop(ir, (ta_ir_drop_fields){.value = call->callee});
    body[count++] = result;
    for (uint32_t index = 0; index < count; ++index)
        if (body[index] == 0) return 0;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[result].type, .body = {body, count}});
}

/* The one selector for bare and member calls with a proven definition. Direct and inlined calls
 * use the typed entry; guarded calls tag-check dynamic arguments and fall back to the general
 * entry; dynamic dispatch carries the evaluated receiver and callee. A member call is direct only
 * when the definition is receiver-independent; its read stays before the arguments. Optional
 * chains keep their guard and dispatch dynamically. */
static uint32_t ta_tree_select_call(ta_tree_lowering *lowering, const ta_tree_call_selection *call)
{
    ta_program *program = lowering->program;
    const ta_function *callee = &program->functions[call->definition];
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = call->arguments;
    uint32_t height = lowering->value_count;
    uint32_t site = call->site;
    uint32_t dispatch_site = call->dispatch_site ? call->dispatch_site : site;
    bool member = call->member;
    bool optional = call->optional;
    bool by_list = ta_tree_by_list(lowering, &call->frame->node);
    bool specialize = call->call != TA_RESOLVE_NONE && !optional && !by_list &&
        (!member || ta_call_receiver_independent(program, call->definition));
    if (specialize) {
        uint32_t specialized = ta_tree_specialized_call(lowering, call);
        if (ir->failed) return 0;
        if (specialized != 0) {
            if (!member) return specialized;
            uint32_t wrapped = ta_tree_member_effects(lowering, call, specialized);
            if (wrapped != 0) ta_tree_multi_result_revalue(lowering, specialized, wrapped);
            return wrapped;
        }
    }
    if (!ta_tree_materialize_record_arguments(lowering, call)) {
        if (!ir->failed) ir->failed = true;
        return 0;
    }
    tinyparse_tree_cursor_storage arguments;
    bool self = callee == lowering->body->function && callee->infer_result;
    bool unsettled = callee->infer_result && !ta_function_written(callee) && !(self && lowering->widening->self_result);
    uint8_t refusal = optional ? TA_OPTIONAL_CALL : unsettled ? TA_UNSETTLED :
        by_list || !ta_tree_argument_node(lowering, &call->frame->node, &arguments) ? TA_CALL_SHAPE :
        member && !ta_call_receiver_independent(program, call->definition) ? TA_RECEIVER :
        ta_ir_call_refusal(ir, callee, values);
    /* Direct and guarded calls use the typed entry, which takes every parameter: an omitted
     * trailing parameter is undefined, in its own slot. The value stack already
     * holds the supplied arguments, so pad there and give it back before leaving. */
    if (refusal == TA_DIRECT || (refusal == TA_ARGUMENT_TYPE && !self)) {
        for (uint32_t index = values.count; index < callee->parameter_count; ++index) {
            if (!ta_tree_push(lowering, ta_tree_undefined(ir))) {
                lowering->value_count = height;
                return 0;
            }
        }
        values = ta_tree_values(lowering, call->frame);
        uint32_t result = 0;
        if (refusal == TA_ARGUMENT_TYPE)
            result = ta_tree_guarded_call(lowering, &(ta_tree_guarded_site){call->definition, site}, values);
        else if (!self) result = ta_tree_inline_call(lowering, callee, (ta_tree_inline_site){values, site});
        if (refusal == TA_DIRECT && !result && !ir->failed) {
            result = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                .definition = call->definition,
                .type = self ? lowering->widening->self_result : callee->result_type,
                .site = site,
                .arguments = values});
        }
        lowering->value_count = height;
        if (ir->failed) return 0;
        if (result || refusal == TA_DIRECT) return ta_tree_member_effects(lowering, call, result);
    }
    if (self) lowering->widening->self_called = true;
    uint32_t receiver = call->receiver, callee_value = call->callee;
    if (!member) {
        if (!ta_address_definition(lowering->body, call->definition)) return 0;
        receiver = ta_tree_undefined(ir);
        callee_value = ta_ir_box(ir, ta_tree_definition_function(lowering, call->definition, site), site);
        if (receiver == 0 || callee_value == 0) return 0;
    } else if (receiver == 0 || callee_value == 0) {
        return 0;
    }
    uint32_t dispatched = ta_tree_dispatch(lowering, call->frame, (ta_tree_dispatch_target){
        receiver, callee_value, dispatch_site, call->closure});
    if (dispatched == 0) return 0;
    if (ir->nodes[dispatched].kind == TA_IR_CALL_DEFINITION) ir->nodes[dispatched].refusal = refusal;
    /* Selection uses a boxed ABI, but a proven definition still returns its declared scalar.
     * Spread/list calls, optional chains and async/generator callees keep the dispatch result. */
    uint8_t contract = ta_tree_call_contract(callee);
    if (contract && !by_list && !optional) {
        dispatched = ta_tree_assert_scalar(lowering, dispatched, contract);
        if (dispatched == 0) return 0;
    }
    return dispatched;
}

/* A call of a top-level function by its name: the shared selector with undefined as receiver. */
static bool ta_tree_call_leave(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t definition)
{
    const ta_tree_frame *chain = lowering->frame_count >= 2 ?
        &(*ta_tree_frame_at(lowering, lowering->frame_count - 2)) : NULL;
    if (chain != NULL && chain->callback_formal != NULL) {
        uint32_t result = ta_tree_callback_formal_call(lowering, frame, chain->callback_formal);
        if (result == 0 || lowering->ir.failed) return false;
        return ta_tree_push(lowering, ta_tree_callee_zone(lowering, result));
    }
    ta_tree_call_selection call = {
        .frame = frame,
        .definition = definition,
        .arguments = ta_tree_values(lowering, frame),
        .site = ta_tree_site(lowering, &frame->node),
        .call = chain != NULL ? chain->call : TA_RESOLVE_NONE,
    };
    uint32_t result = ta_tree_select_call(lowering, &call);
    if (result == 0 || lowering->ir.failed) return false;
    return ta_tree_push(lowering, ta_tree_callee_zone(lowering, result));
}

/* The call's tail walks its arguments only. */
static bool ta_tree_call_tail(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_arguments;
    return true;
}

/* A chain of member accesses and calls (member_or_call): a direct call of a top-level function is
 * settled on entering (ta_tree_call_enter); any other chain keeps its value at the frame's first
 * value, which each tail replaces: a property read, an index, a call. A property or an index that
 * a call follows is that call's method: its receiver and key wait in state until the call. */

/* The chain a tail belongs to: its parent's frame, a member_or_call of a value. */
static ta_tree_frame *ta_tree_chain(ta_tree_lowering *lowering)
{
    if (lowering->frame_count < 2) return NULL;
    ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    return chain->symbol == TA_GRAMMAR_member_or_call && chain->state[1] == TA_TREE_CHAIN_VALUE ? chain : NULL;
}

/* Whether the tail after node is a call: its first child the arguments or a tag's template. */
static bool ta_tree_called(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage next = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&next;
    /* The next tail but TypeScript's x! and f<T>, which erase. */
    for (;;) {
        do {
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        } while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
        tinyparse_tree_cursor_storage first = next;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) break;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening != TA_GRAMMAR_non_null_bang && opening != TA_GRAMMAR_type_arguments_instantiation) break;
    }
    if (!ta_tree_tail_first(lowering, cursor)) return false;
    if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_QUESTION_DOT && !ta_tree_tail_next(lowering, cursor))
        return false;
    if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_type_arguments && !tinyparse_tree_cursor_goto_next_sibling(cursor))
        return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    return symbol == TA_GRAMMAR_arguments || symbol == TA_GRAMMAR_template_string;
}

/* Whether node is the last tail of the member target ta_tree_member_reference asked the walk for:
 * its key is kept, not read (ta_tree_chain_leave leaves the object and the key). */
static bool ta_tree_reference_tail(const ta_tree_lowering *lowering, const ta_tree_frame *chain,
                                   const tinyparse_tree_cursor_storage *node)
{
    if (lowering->reference_end == 0 || lowering->reference_frame >= lowering->frame_count ||
        chain != &(*ta_tree_frame_at(lowering, lowering->reference_frame))) return false;
    tinyparse_tree_cursor_storage next = *node;
    while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&next))
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&next) == TA_GRAMMAR_call_tail) return false;
    return true;
}

/* A read of key from a tagged receiver: by name (an interned string) or by a computed key. */
static uint32_t ta_tree_member_read(ta_tree_lowering *lowering, ta_tree_frame *chain, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t receiver = lowering->values[chain->values], key = chain->state[0];
    if (chain->member_slot) {
        int32_t slot = chain->member_slot - 1;
        chain->member_slot = 0;
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){receiver, key, ta_tree_word(ir, slot)}, 3}});
    }
    uint32_t read;
    if (ir->nodes[key].type == TA_STRING && ir->nodes[key].kind == TA_IR_I32_CONST)
        read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_READ_FIELD, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){receiver, ta_tree_member_name(ir, key)}, 2}});
    else read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){receiver, key}, 2}});
    return read;
}

/* The explicit scalar element contract the resolver recorded on a binding (stable aliases
 * inherit it in ta_tree_scan); none when the binding has no explicit element annotation. */
static ta_tree_field_contract ta_tree_binding_element(const ta_tree_lowering *lowering, uint32_t binding)
{
    ta_tree_field_contract none = {.slot = UINT32_MAX};
    const ta_resolved_source *resolved = lowering->resolved;
    if (resolved == NULL || binding >= resolved->binding_count) return none;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->element_contract == 0) return none;
    return (ta_tree_field_contract){.slot = UINT32_MAX, .value_type = entry->element_contract, .optional = entry->element_optional};
}

ta_tree_field_contract ta_tree_element_contract(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_tree_field_contract none = {.slot = UINT32_MAX};
    if (lowering == NULL || lowering->resolved == NULL || node == NULL) return none;
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) == TA_GRAMMAR_identifier) {
        uint32_t binding = ta_tree_binding_at(lowering, node);
        if (binding != TA_RESOLVE_NONE) {
            ta_tree_field_contract contract = ta_tree_binding_element(lowering, binding);
            if (contract.value_type != 0) return contract;
        }
    }
    ta_hint_field field = ta_hint_expression_element(&(ta_hint_node_query){.syntax = lowering->syntax,
        .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text, .node = node});
    if (field.value_type == 0) return none;
    return (ta_tree_field_contract){.slot = UINT32_MAX, .value_type = field.value_type, .optional = field.optional};
}

/* A member's key and its independently predicted slot and explicit value contract. */
typedef struct { uint32_t key; ta_hint_field field; } ta_tree_member_key;

/* A member's key settled: read now (by its predicted slot when there is one), or kept for the call
 * that follows. */
static bool ta_tree_member(ta_tree_lowering *lowering, ta_tree_frame *frame, ta_tree_member_key member)
{
    uint32_t key = member.key;
    int32_t slot = member.field.slot == UINT32_MAX ? -1 : (int32_t)member.field.slot;
    ta_tree_frame *chain = ta_tree_chain(lowering);
    if (chain == NULL || key == 0 || chain->state[0] != 0) return false;
    chain->member_definition = 0;
    chain->call = TA_RESOLVE_NONE;
    uint32_t receiver = lowering->values[chain->values];
    /* A receiver of a known type (a string's length, a closure's name) is read as a tagged one. */
    if (!ta_tree_operand(lowering->ir.nodes[receiver].type)) return false;
    if (!ta_tree_called(lowering, &frame->node) && !ta_tree_reference_tail(lowering, chain, &frame->node) &&
        slot < 0 && lowering->ir.nodes[receiver].type == TA_ARRAY && lowering->ir.nodes[key].type == TA_NUMBER) {
        uint32_t site = ta_tree_site(lowering, &frame->node);
        lowering->values[chain->values] = ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_ARRAY_READ, .type = TA_DYNAMIC, .site = site,
            .arguments = {(uint32_t[]){receiver, key}, 2}});
        lowering->values[chain->values] = ta_tree_check_field(lowering, lowering->values[chain->values],
            (ta_tree_field_contract){.slot = member.field.slot, .value_type = member.field.value_type,
                .optional = member.field.optional, .uninitialized = member.field.uninitialized});
        return lowering->values[chain->values] != 0;
    }
    /* Arrays and primitive strings have an own length which nothing replaces. A string's
     * intrinsic gives an i32 count; expose its property as a JavaScript number. */
    tinyparse_tree_cursor_storage name = frame->node;
    if (!ta_tree_called(lowering, &frame->node) && !ta_tree_reference_tail(lowering, chain, &frame->node) &&
        (lowering->ir.nodes[receiver].type == TA_ARRAY || lowering->ir.nodes[receiver].type == TA_STRING) &&
        lowering->ir.nodes[key].type == TA_STRING &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &name) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_identifier_name &&
        ta_equal(ta_tree_text(lowering, &name), ta_text("length"))) {
        bool string = lowering->ir.nodes[receiver].type == TA_STRING;
        uint32_t length = ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = string ? TA_INTRINSIC_STRING_LENGTH : TA_INTRINSIC_ARRAY_LENGTH,
            .type = string ? TA_BOOLEAN : TA_NUMBER, .arguments = {&receiver, 1}});
        lowering->values[chain->values] = string ? ta_ir_unary(&lowering->ir, (ta_ir_unary_fields){
            .opcode = TA_IR_OP_F64_CONVERT_I32_U, .type = TA_NUMBER, .operand = length}) : length;
        return lowering->values[chain->values] != 0;
    }
    /* arguments.length while the arguments object is not made yet (ta_tree_arguments_value): the
     * call's count, which nothing can have changed. */
    name = frame->node;
    if (lowering->arguments_lazy && receiver == lowering->arguments_read && !ta_tree_called(lowering, &frame->node) &&
        !ta_tree_reference_tail(lowering, chain, &frame->node) && slot < 0 &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &name) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_identifier_name &&
        ta_equal(ta_tree_text(lowering, &name), ta_text("length"))) {
        ta_ir *ir = &lowering->ir;
        uint32_t site = ta_tree_site(lowering, &name), made = lowering->arguments - 1;
        uint32_t absent = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
            .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = made, .type = TA_DYNAMIC}),
            .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})});
        uint32_t count = ta_ir_box(ir, ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER,
            .operand = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->body->program->arity + 3, .type = TA_BOOLEAN})}), site);
        lowering->values[chain->values] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = made, .type = TA_DYNAMIC});
        chain->state[0] = key;
        uint32_t read = ta_tree_member_read(lowering, chain, site);
        chain->state[0] = 0;
        lowering->values[chain->values] = read == 0 ? 0 : ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = absent,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&count, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&read, 1}})});
        return lowering->values[chain->values] != 0;
    }
    lowering->values[chain->values] = receiver;
    chain->state[0] = key;
    chain->member_slot = (uint8_t)(member.field.slot + 1u);
    if (ta_tree_called(lowering, &frame->node)) {
        const ta_resolved_source *resolved = lowering->resolved;
        uint32_t step = ta_resolve_find((ta_resolve_table){resolved->steps, resolved->step_count,
            sizeof *resolved->steps}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node));
        uint32_t call = step == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->steps[step].call;
        uint32_t definition = UINT32_MAX;
        if (call != TA_RESOLVE_NONE && call < resolved->call_count) {
            const ta_resolved_call *edge = &resolved->calls[call];
            if (edge->end > edge->first && edge->end == step + 1) definition = edge->definition;
        }
        chain->member_definition = definition == UINT32_MAX ? 0 : definition + 1;
        chain->call = definition == UINT32_MAX ? TA_RESOLVE_NONE : call;
        return true;
    }
    if (ta_tree_reference_tail(lowering, chain, &frame->node)) return true;
    /* A read reports where V8 does: at a name's property (o.name), at a key's [ (the tail's start). */
    tinyparse_tree_cursor_storage property = frame->node;
    uint32_t site = ta_tree_site(lowering, ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ? &property : &frame->node);
    lowering->values[chain->values] = ta_tree_member_read(lowering, chain, site);
    if (member.field.value_type != 0)
        lowering->values[chain->values] = ta_tree_check_field(lowering, lowering->values[chain->values],
            (ta_tree_field_contract){.slot = member.field.slot, .value_type = member.field.value_type,
                .optional = member.field.optional, .uninitialized = member.field.uninitialized});
    chain->state[0] = 0;
    return lowering->values[chain->values] != 0;
}

/* (o.m)(arguments) and (o?.m)?.(arguments) (13.2.10.1 keeps the reference): a parenthesized member
 * that heads a chain and is called is read as a method, its receiver kept for the call
 * (TA_TREE_REFERENCE_METHOD); any other parenthesized expression is its expression. */
static bool ta_tree_parenthesized_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_tree_frame *chain = ta_tree_chain(lowering);
    if (chain == NULL || chain->state[0] != 0 || lowering->value_count != chain->values ||
        !ta_tree_called(lowering, &frame->node)) return true;
    tinyparse_tree_cursor_storage inner = frame->node;
    while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_parenthesized_expression) {
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner)) return true;
        while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&inner)) return true;
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) != TA_GRAMMAR_member_or_call) return true;
    tinyparse_tree_cursor_storage tail = inner, head = inner;
    bool member = false;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) || !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail))
        return true;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_kw_super) {
        /* (super.m)() and (super[k])() keep super's this; (super())() is a call of what super() returns. */
        tinyparse_tree_cursor_storage first = tail;
        while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_call_tail)
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&first)) return true;
        if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return true;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening != TA_GRAMMAR_TOKEN_DOT && opening != TA_GRAMMAR_TOKEN_LEFT_BRACKET) return true;
        uint32_t receiver = UINT32_MAX, callee = ta_tree_super_reference(lowering, &inner, &receiver);
        if (callee == 0 || receiver == UINT32_MAX) return false;
        frame->visit = TA_TREE_NONE;
        chain->state[0] = TA_TREE_KEPT_RECEIVER | receiver;
        return ta_tree_push(lowering, callee);
    }
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        tinyparse_tree_cursor_storage first = tail;
        if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first)) return true;
        ta_grammar_symbol opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
        if (opening == TA_GRAMMAR_TOKEN_QUESTION_DOT) {
            if (!ta_tree_tail_next(lowering, (tinyparse_tree_cursor *)&first)) return true;
            opening = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first);
            if (opening == TA_GRAMMAR_identifier_name || opening == TA_GRAMMAR_private_property_identifier) opening = TA_GRAMMAR_TOKEN_DOT;
        }
        member = opening == TA_GRAMMAR_TOKEN_DOT || opening == TA_GRAMMAR_TOKEN_LEFT_BRACKET;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    if (!member) return true;
    uint32_t height = lowering->value_count, saved_end = lowering->reference_end, saved_frame = lowering->reference_frame;
    lowering->reference_end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)&inner);
    lowering->reference_frame = lowering->frame_count;
    lowering->reference_use = TA_TREE_REFERENCE_METHOD;
    lowering->reference_receiver = UINT32_MAX;
    bool lowered = ta_tree_lower(lowering, &inner);
    lowering->reference_use = 0;
    lowering->reference_end = saved_end;
    lowering->reference_frame = saved_frame;
    if (!lowered || lowering->value_count != height + 1 || lowering->reference_receiver == UINT32_MAX) return false;
    frame->visit = TA_TREE_NONE;
    chain->state[0] = TA_TREE_KEPT_RECEIVER | lowering->reference_receiver;
    return true;
}

/* An optional tail's guard (13.3.9.1): the chain's value so far, kept and tested; when it is undefined
 * or null the whole chain is undefined, a branch out of the chain's block (state[2], made at its first
 * ?.). A method called optionally, a.b?.(), keeps its receiver while its callee is tested
 * (TA_TREE_KEPT_RECEIVER). */
static bool ta_tree_optional(ta_tree_lowering *lowering, ta_tree_frame *chain, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t value = lowering->values[chain->values], receiver = UINT32_MAX;
    if (value == 0 || !ta_tree_operand(ir->nodes[value].type) || (chain->state[0] & TA_TREE_COLLECTION_METHOD) != 0) return false;
    if ((chain->state[0] & TA_TREE_KEPT_RECEIVER) != 0) { /* (o.m)?.(arguments): the method read, its receiver kept. */
        receiver = chain->state[0] & ~(uint32_t)TA_TREE_KEPT_RECEIVER;
        chain->state[0] = 0;
    } else if (chain->state[0] != 0) {
        /* o.m?.(arguments): the receiver kept for the call, the method read and tested (13.3.9.1). */
        if ((receiver = ta_tree_temporary(lowering, TA_DYNAMIC)) == UINT32_MAX) return false;
        lowering->values[chain->values] = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = receiver,
            .variable = TA_DYNAMIC, .value = value});
        value = ta_tree_member_read(lowering, chain, site);
        chain->state[0] = 0;
        if (value == 0) return false;
    }
    if (ir->nodes[value].type != TA_DYNAMIC && (value = ta_ir_box(ir, value, site)) == 0) return false;
    if (chain->state[2] == 0) chain->state[2] = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC, .site = site});
    ta_tree_kept kept;
    uint32_t test = ta_tree_nullish(ir, ta_tree_keep(lowering, value, &kept), &kept);
    if (test == 0 || chain->state[2] == 0) return false;
    uint32_t leave = ta_ir_br(ir, (ta_ir_br_fields){.label = chain->state[2], .site = site, .value = ta_tree_undefined(ir)});
    uint32_t guard = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = test,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){leave}, 1}})});
    lowering->values[chain->values] = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
        .body = {(uint32_t[]){guard, ta_tree_kept_value(ir, &kept)}, 2}});
    if (receiver != UINT32_MAX) chain->state[0] = TA_TREE_KEPT_RECEIVER | receiver;
    return true;
}

/* TypeScript's <T>x: erased to its expression. */
static bool ta_tree_type_assertion(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_expression;
    return true;
}

/* Math.m(arguments) (21.3.2), where Math is the global and m one of ta_math_methods but fround: its
 * operation on the operands' numbers; and Number(value) (21.1.1.1): its value as a number. The
 * callee is settled on entering, and Math, m and Number are never read. A Math method so called is
 * the first body's of a kernel, which runs only while every method it calls is the original
 * (ta_tree_math_guard, d-patched-builtins), Number(value) likewise while the global Number is the original. */
enum { TA_TREE_MATH_NUMBER = 0xffff };

/* Whether this Math call or Number(value) is lowered by its operation. A body that has called a
 * function or an intrinsic that may run guest code before its first such call is no kernel: it
 * reads Math generically from here on, as the lowering ta_tree_math_guard would ask for, instead
 * of lowering the whole function again. */
static bool ta_tree_math_fast(ta_tree_lowering *lowering)
{
    if (lowering->math_generic || lowering->generic == NULL) return false;
    if (lowering->math_name_count == 0 && !lowering->math_number && !ta_tree_kernel(&lowering->ir)) {
        lowering->math_generic = true;
        lowering->widening->generic_math = true;
        return false;
    }
    return true;
}

static bool ta_tree_math_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = frame->node, tail = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        ta_tree_resolve(lowering, &head).kind != TA_TREE_NAME_NONE) return false;
    bool number = ta_tree_name_is(lowering, &head, ta_text("Number"));
    if (!number && !ta_tree_name_is(lowering, &head, ta_text("Math"))) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail)
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    tinyparse_tree_cursor_storage property = tail, first = tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return false;
    /* A call whose arguments spread (Math.max(...values)) is no kernel's: the generic chain reads the
     * method and spreads its list (ta_tree_spread_dispatch). */
    tinyparse_tree_cursor_storage call = tail;
    for (uint32_t tails = 0; tails < 2; ++tails) {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&call) == TA_GRAMMAR_call_tail && ta_tree_by_list(lowering, &call))
            return false;
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&call)) break;
    }
    if (number) { /* Number(value): its first tail is the call (ta_tree_number_call). */
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments) return false;
        if (ta_tree_math_fast(lowering)) lowering->math_number = true;
        frame->state[0] = TA_TREE_MATH_NUMBER;
        return true;
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
        !ta_tree_called(lowering, &tail)) return false;
    if (!ta_tree_math_fast(lowering)) return false;
    for (size_t row = 0; row < sizeof ta_math_methods / sizeof ta_math_methods[0]; ++row) {
        if (ta_ir_source_operation(ta_math_methods[row].opcode) == TA_IR_OP_F32_DEMOTE_F64 ||
            !ta_tree_name_is(lowering, &property, ta_text(ta_math_methods[row].name))) continue;
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){lowering->place, lowering->body},
                (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_tree_text(lowering, &property)}}, &offset))
            return false;
        uint32_t known = 0;
        while (known < lowering->math_name_count && lowering->math_names[known] != offset) ++known;
        if (known == TA_TREE_MATH_NAMES) return false;
        if (known == lowering->math_name_count) lowering->math_names[lowering->math_name_count++] = offset;
        frame->state[0] = (uint32_t)row;
        return true;
    }
    return false;
}

/* A call of a static method on Reflect, JSON, or Date (Reflect.get(...), JSON.stringify(...),
 * Date.now(...)): guards with TA_INTRINSIC_STATIC_ORIGINAL and calls the native directly without
 * materializing globalThis, falling back to the ordinary global lookup when builtins are patched.
 * A built-in's source calls the realm's own static method of any owner, unguarded
 * (d-patched-builtins). */
static bool ta_tree_static_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    bool builtins = lowering->program->builtins;
    if ((lowering->body->library && !builtins) || lowering->compilation->wrapped.direct) return false;
    tinyparse_tree_cursor_storage head = frame->node, tail = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        ta_tree_resolve(lowering, &head).kind != TA_TREE_NAME_NONE) return false;
    ta_bytes owner = ta_tree_text(lowering, &head);
    if (!builtins && !(ta_equal(owner, ta_text("Reflect")) || ta_equal(owner, ta_text("JSON")) || ta_equal(owner, ta_text("Date"))))
        return false;
    if (ta_tree_session_name(lowering, owner).kind == TA_TREE_NAME_SESSION ||
        ta_module_name(lowering->program, lowering->place->source_index, owner) != NULL ||
        ta_callable(lowering->program, lowering->place->source_index, owner) != UINT32_MAX) return false;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail)
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    tinyparse_tree_cursor_storage first = tail, property = tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
    tinyparse_tree_cursor_storage call = tail;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&call)) return false;
    } while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&call) != TA_GRAMMAR_call_tail);
    tinyparse_tree_cursor_storage opening = call;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&opening) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&opening) != TA_GRAMMAR_arguments ||
        ta_tree_by_list(lowering, &call)) return false;
    ta_bytes member = ta_tree_text(lowering, &property);
    /* Reflect.construct called directly constructs in line (ta_tree_reflect_construction); only its
     * value is the native. A built-in's calls the native. */
    if (!builtins && ta_equal(owner, ta_text("Reflect")) && ta_equal(member, ta_text("construct"))) return false;
    for (uint32_t i = 1; i < (uint32_t)(sizeof ta_static_functions / sizeof ta_static_functions[0]); ++i) {
        if (ta_equal(owner, ta_text(ta_static_functions[i].owner)) &&
            ta_equal(member, ta_text(ta_static_functions[i].member))) {
            frame->state[0] = i;
            return true;
        }
    }
    return false;
}

static bool ta_tree_static_leave(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t index)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (lowering->program->builtins) {
        /* The realm's own owner and method, never the live member; a namespace's method (Reflect,
         * JSON) has no use for its receiver, which is then undefined. */
        ta_bytes name = ta_text(ta_static_functions[index].owner);
        bool constructor = false;
        for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i)
            constructor = constructor || ta_equal(name, ta_text(ta_native_method_at(ta_initial_globals[i])->name));
        uint32_t owner = constructor ? ta_tree_global_read(lowering, name, site) : ta_tree_undefined(ir);
        if (owner == 0) return false;
        uint32_t method = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | ta_static_functions[index].id,
            .type = TA_DYNAMIC});
        uint32_t called = ta_tree_dispatch(lowering, frame, (ta_tree_dispatch_target){owner, method, site, 0});
        return called != 0 && ta_tree_push(lowering, called);
    }
    uint32_t receiver_local = ta_tree_temporary(lowering, TA_DYNAMIC);
    uint32_t callee_local = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (receiver_local == UINT32_MAX || callee_local == UINT32_MAX) return false;
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body},
            (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text(ta_static_functions[index].member)}},
            &key)) return false;
    uint32_t guard = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STATIC_ORIGINAL,
        .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)index)}, 1}});
    uint32_t fast_body[2] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = receiver_local, .variable = TA_DYNAMIC, .value = ta_tree_undefined(ir)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee_local, .variable = TA_DYNAMIC,
            .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | ta_static_functions[index].id,
                .type = TA_DYNAMIC})})
    };
    uint32_t owner_value = ta_tree_global_read(lowering, ta_text(ta_static_functions[index].owner), site);
    if (owner_value == 0) return false;
    uint32_t slow_receiver = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = receiver_local, .variable = TA_DYNAMIC,
        .value = owner_value});
    uint32_t slow_callee = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_READ_FIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){slow_receiver, ta_tree_word(ir, (int32_t)key)}, 2}});
    uint32_t slow_set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee_local, .variable = TA_DYNAMIC, .value = slow_callee});
    uint32_t resolved = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = guard,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {fast_body, 2}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){slow_set}, 1}})});
    uint32_t receiver = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){resolved,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = receiver_local, .type = TA_DYNAMIC})}, 2}});
    uint32_t callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee_local, .type = TA_DYNAMIC});
    uint32_t dispatched = ta_tree_dispatch(lowering, frame, (ta_tree_dispatch_target){receiver, callee, site, 0});
    return dispatched != 0 && ta_tree_push(lowering, dispatched);
}

/* A Math chain's tails: .m reads nothing, the call walks its arguments. */
static bool ta_tree_math_tail(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage first = frame->node;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_TOKEN_DOT) {
        frame->visit = TA_TREE_NONE;
        frame->state[0] = 0;
        return true;
    }
    frame->state[0] = 2;
    return ta_tree_call_tail(lowering, frame);
}

/* An operand as a number: a primitive of a known type converted in place, anything else by
 * ToNumber (value_numeric_plus), which may run guest code. */
static uint32_t ta_tree_math_number(ta_ir *ir, uint32_t value, uint32_t site)
{
    switch (ir->nodes[value].type) {
    case TA_NUMBER: return value;
    case TA_BOOLEAN: case TA_NULL:
        return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = value});
    case TA_STRING:
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_TO_NUMBER,
            .type = TA_NUMBER, .site = site, .arguments = {(uint32_t[]){value}, 1}});
    default:
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NUMERIC_PLUS,
            .type = TA_NUMBER, .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, value, site)}, 1}});
    }
}

/* Number(value): ToNumeric, a BigInt's number (21.1.1.1). */
static uint32_t ta_tree_number_value(ta_ir *ir, uint32_t value, uint32_t site)
{
    uint8_t type = ir->nodes[value].type;
    if (type == TA_NUMBER || type == TA_BOOLEAN || type == TA_NULL || type == TA_STRING) return ta_tree_math_number(ir, value, site);
    if (type == TA_BIGINT)
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BIGINT_TO_NUMBER,
            .type = TA_NUMBER, .site = site, .arguments = {(uint32_t[]){value}, 1}});
    if (!ta_tree_operand(type)) return 0;
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TO_NUMBER,
        .type = TA_NUMBER, .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, value, site)}, 1}});
}

static bool ta_tree_math_primitive(uint8_t type)
{
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_NULL || type == TA_STRING;
}

/* Number(arguments) outside a kernel (13.3.6.1, d-patched-builtins): Number read as the call reads its
 * callee, before the arguments: when it is the realm's own (constructor_original, which runs no guest
 * code) the conversion, folded for a string literal; otherwise the callee read then and called with
 * the arguments, each evaluated once. */
typedef struct {
    const ta_tree_frame *chain;
    const uint32_t *operands;
    uint32_t count, site;
} ta_tree_number_call_input;

/* A string literal's value as a Number, folded; 0 when the operand is not one. */
static uint32_t ta_tree_number_literal(ta_tree_lowering *lowering, uint32_t operand)
{
    const ta_ir_node *node = &lowering->ir.nodes[operand];
    if (node->kind != TA_IR_I32_CONST || node->type != TA_STRING) return 0;
    ta_buffer *data = &lowering->program->data;
    uint32_t offset = (uint32_t)node->bits - lowering->program->literal_base;
    if (offset + 4 > data->length) return 0;
    uint32_t units = 0;
    for (unsigned index = 0; index < 4; ++index) units |= (uint32_t)data->data[offset + index] << (8 * index);
    if ((size_t)units * 2 > data->length - offset - 4) return 0;
    double value;
    if (!ta_parse_number((ta_bytes){data->data + offset + 4, (size_t)units * 2}, TA_NUMBER_STRING, &value)) return 0;
    return ta_ir_f64_const(&lowering->ir, (ta_ir_f64_const_fields){.f64 = value});
}

static bool ta_tree_number_call(ta_tree_lowering *lowering, const ta_tree_number_call_input *input)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = input->site, arity = lowering->program->arity;
    tinyparse_tree_cursor_storage head = input->chain->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) || input->count > arity || arity + 3 > TA_MAX_OPERANDS) return false;
    ta_tree_name name = ta_tree_global_name(lowering, &head);
    if (name.kind != TA_TREE_NAME_GLOBAL) return false;
    if (input->count == 1 && ta_tree_number_literal(lowering, input->operands[0]) == 0) {
        uint32_t value = input->operands[0];
        if (!ta_tree_operand(ir->nodes[value].type)) return false;
        uint32_t bound = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, TA_NATIVE_GLOBAL_NUMBER)}, 1}});
        uint32_t result = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CALL_UNARY,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){bound, ta_ir_box(ir, value, site)}, 2}});
        if (result == 0) return false;
        ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
        chain->state[0] = 0;
        chain->state[1] = TA_TREE_CHAIN_VALUE;
        return ta_tree_push(lowering, result);
    }
    uint32_t original = ta_tree_temporary(lowering, TA_BOOLEAN), callee = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (original == UINT32_MAX || callee == UINT32_MAX) return false;
    uint32_t statements[TA_MAX_OPERANDS + 4], count = 0;
    statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = original, .variable = TA_BOOLEAN,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CONSTRUCTOR_ORIGINAL,
            .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, TA_NATIVE_GLOBAL_NUMBER)}, 1}})});
    uint32_t is_original = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = original, .type = TA_BOOLEAN});
    uint32_t read = ta_tree_name_read(lowering, &name);
    if (read == 0) return false;
    statements[count++] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = is_original}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_local_set(ir, (ta_ir_local_set_fields){
            .local = callee, .variable = TA_DYNAMIC, .value = ta_ir_box(ir, read, site)})}, 1}})});
    /* The arguments, each evaluated into a temporary after the callee; the first converted. */
    uint32_t arguments[TA_MAX_OPERANDS + 3], converted = input->count == 0 ? ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0}) : 0;
    for (uint32_t index = 0; index < input->count; ++index) {
        uint32_t value = input->operands[index];
        uint8_t type = ir->nodes[value].type;
        uint32_t local = ta_tree_operand(type) ? ta_tree_temporary(lowering, type) : UINT32_MAX;
        if (local == UINT32_MAX) return false;
        uint32_t folded = index == 0 ? ta_tree_number_literal(lowering, value) : 0;
        statements[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = local, .variable = type, .value = value});
        if (index == 0 && (converted = folded != 0 ? folded : ta_tree_number_value(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){
            .local = local, .type = type}), site)) == 0) return false;
        arguments[2 + index] = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local, .type = type}), site);
    }
    arguments[0] = ta_tree_undefined(ir);
    arguments[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC});
    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = site, .arguments = {arguments, input->count + 2}});
    uint32_t choice = ta_tree_choose(ir, &(ta_tree_choice){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = original,
        .type = TA_BOOLEAN}), converted, call, site});
    if (choice == 0) return false;
    statements[count++] = choice;
    ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    chain->state[0] = 0;
    chain->state[1] = TA_TREE_CHAIN_VALUE;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, count}}));
}

/* The call: every argument evaluated in order, then the ones the method reads converted to numbers
 * in order (7.1.4), then the operation. When a conversion may run guest code or an argument is not
 * read, the arguments go to temporaries first, so no conversion runs before a later argument. */
static bool ta_tree_math_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    if (frame->state[0] == 0) return ta_tree_values(lowering, frame).count == 0;
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    bool conversion = chain->state[0] == TA_TREE_MATH_NUMBER;
    uint8_t kind = conversion ? TA_MATH_UNARY : ta_math_methods[chain->state[0]].kind;
    uint8_t opcode = conversion ? 0 : ta_ir_source_operation(ta_math_methods[chain->state[0]].opcode);
    uint32_t site = ta_tree_site(lowering, &frame->node), count = values.count;
    if (conversion && !lowering->math_number)
        return ta_tree_number_call(lowering, &(ta_tree_number_call_input){chain, values.nodes, count, site});
    uint32_t read = kind == TA_MATH_HOST ? 0 : kind == TA_MATH_FOLD ? count :
        kind == TA_MATH_UNARY || opcode != TA_IR_OP_I32_MUL ? 1 : 2;
    if (read > count) read = count;
    bool spill = count > read;
    for (uint32_t index = 0; index < count; ++index)
        if (!ta_tree_math_primitive(ir->nodes[values.nodes[index]].type) && count > 1) spill = true;
    if (count > TA_MAX_OPERANDS) return false;
    uint32_t operands[TA_MAX_OPERANDS], body[TA_MAX_OPERANDS + 1], statements = 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t value = values.nodes[index];
        uint8_t type = ir->nodes[value].type;
        if (!spill) { operands[index] = value; continue; }
        uint32_t local = ta_tree_temporary(lowering, type);
        if (local == UINT32_MAX) return false;
        body[statements++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = local, .variable = type, .value = value});
        operands[index] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local, .type = type});
    }
    uint32_t result = 0;
    if (kind == TA_MATH_HOST) {
        result = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_RANDOM_NEXT, .type = TA_NUMBER, .site = site});
    } else if (kind == TA_MATH_WORD) {
        uint32_t words[2];
        uint32_t arity = opcode == TA_IR_OP_I32_MUL ? 2 : 1;
        for (uint32_t index = 0; index < arity; ++index) {
            uint32_t number = index < read ? ta_tree_math_number(ir, operands[index], site) : 0;
            if (index < read && number == 0) return false;
            words[index] = index < read ? ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){number}, 1}}) :
                ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN});
        }
        uint32_t word = arity == 2 ?
            ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN, .left = words[0], .right = words[1]}) :
            ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = opcode, .type = TA_BOOLEAN, .operand = words[0]});
        result = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
    } else if (read == 0) {
        result = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = conversion ? 0.0 : opcode == TA_IR_OP_F64_MIN ? 1.0 / 0.0 :
            opcode == TA_IR_OP_F64_MAX ? -1.0 / 0.0 : ta_binary64_nan()});
    } else if (conversion) {
        if ((result = ta_tree_number_value(ir, operands[0], site)) == 0) return false;
    } else {
        for (uint32_t index = 0; index < read; ++index) {
            uint32_t number = ta_tree_math_number(ir, operands[index], site);
            if (number == 0) return false;
            result = kind == TA_MATH_UNARY ?
                ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = opcode, .type = TA_NUMBER, .operand = number}) :
                index == 0 ? number :
                ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_NUMBER, .left = result, .right = number});
        }
    }
    chain->state[0] = 0;
    chain->state[1] = TA_TREE_CHAIN_VALUE;
    if (!spill) return ta_tree_push(lowering, result);
    body[statements++] = result;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {body, statements}}));
}

/* A collection's method called on a receiver of its known kind (m.get(k), s.has(v), s.add(v),
 * m.set(k, v), clear(), delete()): its intrinsic, as the token compiler lowered it, with exactly the
 * arguments the method reads and no spread. Any other call of a member is the generic one. */
static const struct {
    const char *name;
    uint8_t owner;
    uint16_t intrinsic;
    uint8_t result, arity;
} ta_tree_collection_methods[] = {
    {"get", TA_MAP, TA_INTRINSIC_MAP_GET, TA_DYNAMIC, 1},
    {"set", TA_MAP, TA_INTRINSIC_MAP_SET, TA_MAP, 2},
    {"has", TA_MAP, TA_INTRINSIC_MAP_HAS, TA_BOOLEAN, 1},
    {"delete", TA_MAP, TA_INTRINSIC_MAP_DELETE, TA_BOOLEAN, 1},
    {"clear", TA_MAP, TA_INTRINSIC_MAP_CLEAR, TA_VOID, 0},
    {"add", TA_SET, TA_INTRINSIC_SET_ADD_VALUE, TA_SET, 1},
    {"has", TA_SET, TA_INTRINSIC_SET_HAS_VALUE, TA_BOOLEAN, 1},
    {"delete", TA_SET, TA_INTRINSIC_SET_DELETE_VALUE, TA_BOOLEAN, 1},
    {"clear", TA_SET, TA_INTRINSIC_SET_CLEAR, TA_VOID, 0},
};

/* The number of arguments of the call tail after node, or -1 with a spread or no call. */
static int32_t ta_tree_call_arguments(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage next = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&next;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return -1;
    } while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    if (!tinyparse_tree_cursor_goto_first_child(cursor) || ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_arguments ||
        !tinyparse_tree_cursor_goto_first_child(cursor)) return -1;
    int32_t count = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_spread_element) return -1;
        if (ta_tree_argument_symbol(symbol)) ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return count;
}

/* The row of the method named by property that the call after tail makes on receiver, + 1, or 0. */
static uint32_t ta_tree_collection_method(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail,
    uint8_t receiver)
{
    if (receiver != TA_MAP && receiver != TA_SET) return 0;
    /* m.get?.(k) tests the method first: the generic call does (ta_tree_optional). */
    tinyparse_tree_cursor_storage next = *tail;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&next)) return 0;
    } while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&next) != TA_GRAMMAR_call_tail);
    if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&next) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&next) != TA_GRAMMAR_arguments) return 0;
    tinyparse_tree_cursor_storage property = *tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return 0;
    int32_t count = ta_tree_call_arguments(lowering, tail);
    for (size_t row = 0; row < sizeof ta_tree_collection_methods / sizeof ta_tree_collection_methods[0]; ++row)
        if (ta_tree_collection_methods[row].owner == receiver && (int32_t)ta_tree_collection_methods[row].arity == count &&
            ta_tree_name_is(lowering, &property, ta_text(ta_tree_collection_methods[row].name))) return (uint32_t)row + 1;
    return 0;
}

/* The intrinsic call of a collection method chosen at its member (chain->state[0], its row + 1 with
 * TA_TREE_COLLECTION_METHOD, which no IR node's index reaches: state[2] is an optional chain's block). */
static uint32_t ta_tree_collection_call(ta_tree_lowering *lowering, ta_tree_frame *chain, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    size_t row = (chain->state[0] & ~(uint32_t)TA_TREE_COLLECTION_METHOD) - 1;
    uint32_t site = ta_tree_site(lowering, &frame->node), arguments[3];
    if (values.count != ta_tree_collection_methods[row].arity) return 0;
    arguments[0] = lowering->values[chain->values];
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        arguments[1 + index] = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
    }
    chain->state[0] = 0;
    uint8_t result = ta_tree_collection_methods[row].result;
    uint32_t call = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = ta_tree_collection_methods[row].intrinsic,
        .type = result, .site = site, .arguments = {arguments, values.count + 1}});
    if (result != TA_VOID) return call;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){call, ta_tree_undefined(ir)}, 2}});
}


/* Whether the tail is a tag's template after an optional chain (a?.b`c`): an early error (13.3.1.1),
 * reported. */
static bool ta_tree_optional_tag(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage first = frame->node, tail;
    if (lowering->frame_count < 2 || !ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_template_string) return false;
    tail = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).node;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return false;
    do {
        if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&tail) >= start) return false;
        first = tail;
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) == TA_GRAMMAR_call_tail &&
            ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first) &&
            ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_TOKEN_QUESTION_DOT)
            return (void)ta_tree_early_error(lowering, &frame->node, "a tagged template in an optional chain"), true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    return false;
}

/* Whether the tail starts an optional chain on new without arguments (new a?.b, new a.b?.()): an
 * early error, reported: an optional chain follows a member or a call expression (13.3), and new
 * without arguments is neither. */
static bool ta_tree_optional_new(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage first = frame->node, head, arguments;
    if (lowering->frame_count < 2 || !ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_QUESTION_DOT) return false;
    head = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_new_expression) return false;
    arguments = head;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return false;
    return (void)ta_tree_early_error(lowering, &frame->node, "an optional chain on new without arguments"), true;
}

/* A split record parameter's first member read: the field's hidden ABI parameter, with its
 * explicit field contract checked as the ordinary read would. */
static bool ta_tree_specialization_field(ta_tree_lowering *lowering, ta_tree_frame *chain, ta_tree_frame *tail)
{
    const ta_function *function = lowering->body->function;
    const ta_specialization_variant *spec = function->specialization;
    if (spec == NULL || chain == NULL || tail == NULL) return false;
    tinyparse_tree_cursor_storage head = chain->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return false;
    uint32_t binding = ta_tree_binding_at(lowering, &head);
    if (binding == TA_RESOLVE_NONE) return false;
    uint32_t slot = UINT32_MAX;
    for (uint32_t at = 0; at < lowering->local_count; ++at)
        if (lowering->locals[at].binding == binding) {
            slot = lowering->locals[at].slot;
            break;
        }
    if (slot >= spec->source_parameter_count || spec->record_shapes[slot] == NULL) return false;
    ta_syntax_node child = {lowering->syntax, chain->node};
    ta_syntax_node first = {0};
    for (bool more = ta_node_first(&child); more; more = ta_node_next(&child)) {
        if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&child.storage) != TA_GRAMMAR_call_tail) continue;
        first = child;
        break;
    }
    if (first.syntax == NULL || tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&first.storage) !=
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&tail->node)) return false;
    ta_syntax_node part = {lowering->syntax, tail->node};
    if (!ta_node_first(&part)) return false;
    ta_grammar_symbol token = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&part.storage);
    bool optional_read = token == TA_GRAMMAR_TOKEN_QUESTION_DOT;
    if (optional_read || token == TA_GRAMMAR_TOKEN_DOT) {
        if (!ta_node_next(&part)) return false;
    } else return false;
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&part.storage) != TA_GRAMMAR_identifier_name) return false;
    tinyparse_tree_cursor_storage property = tail->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
    ta_bytes name = ta_tree_text(lowering, &property);
    const ta_ts_summary *shape = spec->record_shapes[slot];
    uint32_t field = UINT32_MAX;
    for (uint32_t at = 0; at < shape->count; ++at)
        if (ta_resolve_same_name(shape->fields[at].name, name)) {
            field = at;
            break;
        }
    if (field == UINT32_MAX || spec->record_bases[slot] == TA_SPECIALIZATION_NO_SLOT) return false;
    uint32_t hidden = (uint32_t)spec->record_bases[slot] + field;
    if (hidden >= spec->parameter_count) return false;
    uint8_t type = spec->parameter_types[hidden];
    uint32_t value = ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = hidden, .type = type});
    if (value == 0) return false;
    const ta_ts_field *declared = &shape->fields[field];
    if (declared->type != 0)
        value = ta_tree_check_field(lowering, value, (ta_tree_field_contract){.slot = UINT32_MAX,
            .value_type = declared->type, .optional = declared->optional});
    if (value == 0) return false;
    if (optional_read && spec->record_presence[slot] != TA_SPECIALIZATION_NO_SLOT) {
        uint32_t presence = spec->record_presence[slot];
        if (presence >= spec->parameter_count) return false;
        uint32_t condition = ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = presence, .type = TA_BOOLEAN});
        uint32_t absent = ta_tree_undefined(&lowering->ir);
        value = ta_tree_choose(&lowering->ir, &(ta_tree_choice){condition, value, absent,
            ta_tree_site(lowering, &tail->node)});
        if (value == 0) return false;
    }
    lowering->values[chain->values] = value;
    return true;
}

/* The pending multi-result of a direct call or of a local holding one. A local matches only while
 * the alias's own binding still holds the slot: a later local that reuses the slot after a block
 * closes is a different binding and keeps its own ordinary member read. */
static const ta_tree_multi_result *ta_tree_result_base(const ta_tree_lowering *lowering, uint32_t value)
{
    const ta_tree_multi_result *result = ta_tree_multi_result_at(lowering, value);
    if (result != NULL) return result;
    const ta_ir *ir = &lowering->ir;
    if (value == 0 || value >= ir->count || ir->nodes[value].kind != TA_IR_LOCAL_GET) return NULL;
    uint32_t slot = ir->nodes[value].index;
    for (uint32_t at = lowering->multi_result_count; at-- > 0;) {
        const ta_tree_multi_result *candidate = &lowering->multi_results[at];
        if (candidate->binding == TA_RESOLVE_NONE) continue;
        for (uint32_t local = 0; local < lowering->local_count; ++local)
            if (lowering->locals[local].binding == candidate->binding && lowering->locals[local].slot == slot)
                return candidate;
    }
    return NULL;
}

/* A member read on a pending private multi-result call or a local holding it: the planned lane,
 * boxed as a property read would be and checked by the member's explicit field contract at the
 * read point. */
static bool ta_tree_result_member(ta_tree_lowering *lowering, ta_tree_frame *chain, ta_tree_frame *tail)
{
    if (chain == NULL || tail == NULL) return false;
    const ta_tree_multi_result *result = ta_tree_result_base(lowering, lowering->values[chain->values]);
    if (result == NULL) return false;
    bool direct = result->consumer == TA_SPECIALIZATION_CONSUMER_MEMBER_READ;
    bool local = result->consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ;
    if (!direct && !local) return false;
    tinyparse_tree_cursor_storage first = tail->node;
    if (!ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT) return false;
    tinyparse_tree_cursor_storage arguments = tail->node;
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return false;
    tinyparse_tree_cursor_storage property = tail->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
    uint32_t ordinal = result->member;
    if (local) {
        if (result->binding == TA_RESOLVE_NONE || result->layout == NULL) return false;
        ta_bytes name = ta_tree_text(lowering, &property);
        if (!ta_specialization_layout_field(&(ta_specialization_field_query){lowering->program, result->layout, name},
                &ordinal)) return false;
    }
    if (ordinal >= result->count) return false;
    uint32_t value = ta_tree_multi_result_lane(lowering, result, ordinal);
    if (value == 0) return false;
    ta_ir *ir = &lowering->ir;
    if (ir->nodes[value].type != TA_DYNAMIC) {
        value = ta_ir_box(ir, value, ta_tree_site(lowering, &property));
        if (value == 0) return false;
    }
    ta_hint_field field = ta_hint_member_field(&(ta_hint_member_query){.syntax = lowering->syntax,
        .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text,
        .chain = &chain->node, .tail = &tail->node, .property = &property});
    if (field.value_type != 0) {
        value = ta_tree_check_field(lowering, value, (ta_tree_field_contract){.slot = field.slot,
            .value_type = field.value_type, .optional = field.optional, .uninitialized = field.uninitialized});
        if (value == 0) return false;
    }
    if (direct) {
        uint32_t steps[] = {result->value, value};
        value = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[value].type, .body = {steps, 2}});
        if (value == 0) return false;
    }
    lowering->values[chain->values] = value;
    chain->state[0] = 0;
    chain->member_slot = 0;
    chain->member_definition = 0;
    return true;
}

static bool ta_tree_tail_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_tree_optional_tag(lowering, frame) || ta_tree_optional_new(lowering, frame)) return false;
    if (lowering->enum_skip_link == tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node) + 1) {
        lowering->enum_skip_link = 0; /* The folded const enum member's link (lower-tree-enum.c). */
        frame->visit = TA_TREE_NONE;
        frame->state[0] = 0;
        return true;
    }
    if (lowering->super_skip_end != 0) { /* The first tails of a chain on super, lowered already (ta_tree_super_value). */
        if (tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node) < lowering->super_skip_end) {
            frame->visit = TA_TREE_NONE;
            frame->state[0] = 0;
            return true;
        }
        lowering->super_skip_end = 0;
    }
    if (ta_tree_settled_call(lowering)) return ta_tree_call_tail(lowering, frame);
    if (ta_tree_math_chain(lowering)) return ta_tree_math_tail(lowering, frame);
    ta_tree_frame *member_chain = ta_tree_chain(lowering);
    if (member_chain == NULL) return false;
    if (ta_tree_result_member(lowering, member_chain, frame)) {
        frame->visit = TA_TREE_NONE;
        frame->state[0] = 0;
        return true;
    }
    if (ta_tree_specialization_field(lowering, member_chain, frame)) {
        frame->visit = TA_TREE_NONE;
        frame->state[0] = 0;
        return true;
    }
    tinyparse_tree_cursor_storage first = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&first;
    if (!ta_tree_tail_first(lowering, cursor)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    if (symbol == TA_GRAMMAR_TOKEN_QUESTION_DOT) {
        /* ?.name, ?.[key] and ?.(arguments): the guard, then the tail as it reads without ?.. */
        if (!ta_tree_optional(lowering, ta_tree_chain(lowering), ta_tree_site(lowering, &frame->node)) ||
            !ta_tree_tail_next(lowering, cursor)) return false;
        symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_identifier_name || symbol == TA_GRAMMAR_private_property_identifier) symbol = TA_GRAMMAR_TOKEN_DOT;
    }
    switch (symbol) {
    case TA_GRAMMAR_TOKEN_DOT: {
        tinyparse_tree_cursor_storage property = frame->node;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return false;
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) == TA_GRAMMAR_private_property_identifier) {
            frame->visit = TA_TREE_NONE; /* o.#x: its private name's symbol (lower-tree-class.c). */
            return ta_tree_member(lowering, frame, (ta_tree_member_key){
                .key = ta_tree_private_name(lowering, &property), .field = {.slot = UINT32_MAX}});
        }
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
        /* An escaped name (o.\u{6F}) is interned decoded (ta_identifier_string), and compared decoded. */
        ta_bytes name = ta_tree_text(lowering, &property);
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = name}}, &offset))
            return false;
        frame->visit = TA_TREE_NONE;
        ta_tree_frame *chain = ta_tree_chain(lowering);
        uint32_t method = chain->state[0] == 0 ?
            ta_tree_collection_method(lowering, &frame->node, lowering->ir.nodes[lowering->values[chain->values]].type) : 0;
        if (method != 0) { /* The receiver and the method wait for the call (ta_tree_collection_call). */
            chain->state[0] = TA_TREE_COLLECTION_METHOD | method;
            return true;
        }
        return ta_tree_member(lowering, frame, (ta_tree_member_key){
            .key = ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}),
            .field = ta_hint_member_field(&(ta_hint_member_query){.syntax = lowering->syntax,
                .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text, .chain = &chain->node,
                .tail = &frame->node, .property = &property})});
    }
    case TA_GRAMMAR_TOKEN_LEFT_BRACKET:
        frame->visit = TA_TREE_FIELD;
        frame->field = TA_GRAMMAR_FIELD_index;
        frame->state[0] = 1;
        return true;
    case TA_GRAMMAR_arguments:
        frame->visit = TA_TREE_FIELD;
        frame->field = TA_GRAMMAR_FIELD_arguments;
        frame->state[0] = 2;
        return true;
    case TA_GRAMMAR_non_null_bang:
    case TA_GRAMMAR_type_arguments_instantiation:
        /* TypeScript's x! and f<T>: erased, the chain's value as it is. */
        frame->visit = TA_TREE_NONE;
        return true;
    case TA_GRAMMAR_template_string: /* A tag's call: the template's values are its arguments (ta_tree_tagged_values). */
        frame->visit = TA_TREE_FIELD;
        frame->field = TA_GRAMMAR_FIELD_template;
        frame->state[0] = 2;
        return true;
    default: return false;
    }
}

/* A call of the chain's value: a method with its receiver, or a function with undefined, through the
 * dispatch driver. */
/* Whether the call tail is Reflect.construct's: the chain's second tail, after .construct on the
 * global Reflect no binding shadows, with its arguments written out. A spread's call reads
 * Reflect.construct and calls the native like any function. */
static bool ta_tree_reflect_construct_call(ta_tree_lowering *lowering, const ta_tree_frame *chain, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = chain->node, tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        !ta_tree_name_is(lowering, &head, ta_text("Reflect")) || ta_tree_resolve(lowering, &head).kind != TA_TREE_NAME_NONE)
        return false;
    tail = head;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail)) return false;
    } while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail);
    tinyparse_tree_cursor_storage property = tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) || !ta_tree_name_is(lowering, &property, ta_text("construct")))
        return false;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail)) return false;
    } while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail);
    return tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&tail) ==
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node) && !ta_tree_by_list(lowering, &frame->node);
}

/* Reflect.construct(target, argumentsList[, newTarget]) (28.1.2): the arguments evaluated in order,
 * target and newTarget (target when absent) required to be constructors, the list's length read as
 * CreateListFromArrayLike does (a TypeError for no object, then Get(list, "length") and its ToNumber
 * on this frame; a list longer than the frame's width refuses at run time), then the construct
 * driver called with newTarget and the list's elements. */
static uint32_t ta_tree_reflect_construction(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t arity = lowering->program->arity, site = ta_tree_site(lowering, &frame->node);
    enum { TA_REFLECT_EXTRA = 8 }; /* Arguments after newTarget: evaluated, then ignored. */
    if (ta_tree_by_list(lowering, &frame->node) || values.count > 3 + TA_REFLECT_EXTRA || arity + 3 > TA_MAX_OPERANDS) return 0;
    uint32_t steps[9 + TA_REFLECT_EXTRA], count = 0, kept[3];
    for (uint32_t index = 0; index < 3; ++index) {
        if (index == 2 && values.count < 3) { kept[2] = kept[0]; break; }
        uint32_t value = index < values.count ? values.nodes[index] : ta_tree_undefined(ir);
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        kept[index] = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (kept[index] == UINT32_MAX) return 0;
        steps[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept[index], .variable = TA_DYNAMIC,
            .value = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site)});
    }
    for (uint32_t index = 3; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        steps[count++] = ir->nodes[value].type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
    }
    for (uint32_t index = 0; index < 3; index += 2) {
        if (index == 2 && kept[2] == kept[0]) break;
        uint32_t checked = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REQUIRE_CONSTRUCTOR,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){
                .local = kept[index], .type = TA_DYNAMIC})}, 1}});
        steps[count++] = ta_ir_drop(ir, (ta_ir_drop_fields){.value = checked});
    }
    uint32_t length = ta_tree_temporary(lowering, TA_BOOLEAN);
    if (length == UINT32_MAX) return 0;
    /* The list an object, then its length read and converted here, where a getter or a valueOf runs
     * on this frame; the intrinsic bounds the number. */
    uint32_t list = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[1], .type = TA_DYNAMIC});
    steps[count++] = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_REQUIRE_OBJECT, .type = TA_DYNAMIC, .site = site, .arguments = {&list, 1}})});
    uint32_t field = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
        .site = site, .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[1], .type = TA_DYNAMIC}),
            ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_FIELD_LENGTH, .type = TA_STRING}), site)}, 2}});
    uint32_t number = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TO_NUMBER,
        .type = TA_NUMBER, .site = site, .arguments = {&field, 1}});
    steps[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = length, .variable = TA_BOOLEAN,
        .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH,
            .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, number, site), ta_tree_word(ir, (int32_t)arity),
                ta_tree_undefined(ir)}, 3}})});
    uint32_t lanes[TA_MAX_OPERANDS + 3];
    lanes[0] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[2], .type = TA_DYNAMIC});
    lanes[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[0], .type = TA_DYNAMIC});
    for (uint32_t lane = 0; lane < arity; ++lane) {
        uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[1], .type = TA_DYNAMIC}),
                ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)lane}), site)}, 2}});
        uint32_t supplied = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
            .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length, .type = TA_BOOLEAN}), .right = ta_tree_word(ir, (int32_t)lane)});
        uint32_t absent = ta_tree_undefined(ir);
        lanes[2 + lane] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = supplied,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&read, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&absent, 1}})});
    }
    lanes[2 + arity] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length, .type = TA_BOOLEAN});
    steps[count++] = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = UINT32_MAX, .type = TA_DYNAMIC,
        .site = site, .arguments = {lanes, arity + 3}});
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site, .body = {steps, count}});
}

static bool ta_tree_direct_eval(ta_tree_lowering *lowering, const ta_tree_frame *frame);

/* Whether the tail is the chain's first call tail. */
static bool ta_tree_first_call(const ta_tree_lowering *lowering, const ta_tree_frame *chain, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage tail = chain->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &tail)) return false;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail)) return false;
    } while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail);
    return tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&tail) ==
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
}

/* A direct eval's environment (ta_tree_direct_eval_call): the bindings in scope at the call, each a
 * name, its kind ('l' mutable, 'c' read-only, both a cell; 'm' a writable module binding, 'n' a
 * read-only one, both read through SESSION_READ (d-eval-module-bindings, ta_tree_eval_module); 'f' a
 * frame name, its function's arguments object or new.target, in a cell as an arrow takes it (the eval
 * code's function is an arrow of its caller for them); 'u' a
 * binding the call cannot reach: an enclosing function's the function does not capture, or a module's
 * the code cannot read) and its slot: a cell's local, or a module binding's operand. */
enum { TA_TREE_EVAL_INITIAL_NAMES = 64 };
typedef struct {
    ta_bytes name;
    uint32_t slot;
    uint8_t kind;
} ta_tree_eval_slot;

typedef struct {
    ta_tree_lowering *lowering;
    ta_tree_eval_slot *entries;
    uint32_t count, capacity;
    ta_tree_eval_slot inline_entries[TA_TREE_EVAL_INITIAL_NAMES];
} ta_tree_eval_scope;

/* One of the environment's names: its kind and its slot. A later local shadows an earlier one; an
 * outer scope's name never shadows (outer). */
typedef struct { ta_bytes name; uint8_t kind; uint32_t slot; bool outer; } ta_tree_eval_entry;

static bool ta_tree_eval_cell(uint8_t kind) { return kind == 'l' || kind == 'c' || kind == 'f' || kind == 'p'; }

static bool ta_tree_eval_name(ta_tree_eval_scope *scope, const ta_tree_eval_entry *entry)
{
    for (uint32_t i = 0; i < scope->count; ++i)
        if (ta_resolve_same_name(scope->entries[i].name, entry->name)) {
            if (!entry->outer && entry->kind != 'u') scope->entries[i].kind = entry->kind, scope->entries[i].slot = entry->slot;
            return true;
        }
    if (scope->count == scope->capacity) {
        ta_tree_eval_slot *grown = ta_tree_grow_table(scope->lowering,
            (ta_tree_growth){scope->entries, scope->count, &scope->capacity, sizeof *grown});
        if (grown == NULL) return false;
        scope->entries = grown;
    }
    scope->entries[scope->count++] = (ta_tree_eval_slot){.name = entry->name, .slot = entry->slot, .kind = entry->kind};
    return true;
}

/* Writes value in decimal at text's end. */
static size_t ta_tree_eval_decimal(uint8_t *text, uint32_t value)
{
    uint8_t digits[10];
    size_t count = 0, length = 0;
    do { digits[count++] = (uint8_t)('0' + value % 10); value /= 10; } while (value);
    while (count) text[length++] = digits[--count];
    return length;
}

/* The cells of the frame's names for a direct eval's code (ta_tree_direct_eval_call), indexed as
 * ta_eval_frame_names, 0 where the function has none; false when the IR ran out. */
static bool ta_tree_eval_frame_cells(ta_tree_lowering *lowering, uint32_t cells[TA_EVAL_FRAME_NAMES])
{
    ta_ir *ir = &lowering->ir;
    const uint32_t kept[TA_EVAL_FRAME_NAMES] = {lowering->this_cell, lowering->new_target_cell, lowering->arguments_cell,
        lowering->home_cell, lowering->callee_cell, 0, 0};
    for (uint32_t which = 0; which < TA_EVAL_FRAME_NAMES; ++which)
        if (kept[which] != 0) cells[which] = ta_tree_local_cell(lowering, kept[which] - 1);
    uint32_t values[TA_EVAL_FRAME_NAMES] = {0};
    const ta_lexical *own = ta_tree_this_function(lowering), *lexical = lowering->body->lexical;
    /* A field's initializer's and a static block's new.target is undefined (they are methods); a
     * script's top level has none, so its code's new.target is an early error (19.2.1.1 step 5). */
    if (kept[TA_EVAL_FRAME_NEW_TARGET] == 0 && lowering->function != TA_RESOLVE_NONE)
        values[TA_EVAL_FRAME_NEW_TARGET] = own != NULL && (own->initializer || own->static_block) ? ta_tree_undefined(ir) :
            ta_tree_new_target(lowering);
    if (kept[TA_EVAL_FRAME_ARGUMENTS] == 0 && lowering->arguments)
        values[TA_EVAL_FRAME_ARGUMENTS] = ta_tree_arguments_value(lowering);
    if (kept[TA_EVAL_FRAME_SUPER_HOME] == 0 && own != NULL && own->method) cells[TA_EVAL_FRAME_SUPER_HOME] = ta_tree_home_cell(lowering);
    if (own != NULL && own->initializer) values[TA_EVAL_FRAME_INITIALIZER] = ta_tree_undefined(ir);
    /* super() in the derived constructor itself: its function object, as an arrow's (ta_tree_function). */
    if (kept[TA_EVAL_FRAME_SUPER_CALLEE] == 0 && own != NULL && !own->initializer && !own->static_block &&
        own->source.callable_kind == TA_JS_DERIVED && lowering->body->generic_source != NULL && (lexical == NULL || !lexical->arrow))
        values[TA_EVAL_FRAME_SUPER_CALLEE] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->program->arity + 1,
            .type = TA_DYNAMIC});
    for (uint32_t which = 0; which < TA_EVAL_FRAME_NAMES; ++which)
        if (values[which] != 0)
            cells[which] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW,
                .type = TA_BOOLEAN, .arguments = {&values[which], 1}});
    /* Whether super() defines instance fields or parameter properties, which the constructor's code
     * names one by one and the code's super() does not: a class.fields line, whose cell nothing reads,
     * refuses its super() (ta_class_super_call). */
    if (cells[TA_EVAL_FRAME_SUPER_CALLEE] != 0) {
        cells[TA_EVAL_FRAME_CLASS_FIELDS] = ta_tree_instance_fields_cell(lowering);
        if (cells[TA_EVAL_FRAME_CLASS_FIELDS] == 0 && ta_tree_has_parameter_properties(lowering)) {
            uint32_t nothing = ta_tree_undefined(ir);
            cells[TA_EVAL_FRAME_CLASS_FIELDS] = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW,
                .type = TA_BOOLEAN, .arguments = {&nothing, 1}});
        }
    }
    return !ir->failed;
}

/* A class's private name (#x), which a direct eval's code does not name through the records: it is
 * no declaration the code could make. */
static bool ta_tree_private_binding(const ta_resolved_binding *binding)
{
    return binding->name.length != 0 && binding->name.data[0] == '#';
}

/* eval(source, ...) called by its bare name (19.2.1.1 PerformEval, direct, strict): the callee and the
 * arguments evaluated in order; when the callee is the realm's eval, the call is the direct_eval
 * native's, with the caller's this as its receiver and, after the source, the environment: a
 * closure holding the cells of the bindings in scope (the function keeps them all in cells,
 * ta_tree_eval_zones) and the records naming them. Otherwise the callee is called as any value. */
/* Whether a block at the top level around the node declares a binding. */
static bool ta_tree_block_bindings(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    for (uint32_t i = 0; i < resolved->scope_count; ++i) {
        const ta_resolved_scope *scope = &resolved->scopes[i];
        if (scope->function == TA_RESOLVE_NONE && scope->kind != TA_SCOPE_MODULE && scope->first_binding != TA_RESOLVE_NONE &&
            scope->start <= offset && offset < scope->end) return true;
    }
    return false;
}

static uint32_t ta_tree_direct_eval_call(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t callee)
{
    ta_ir *ir = &lowering->ir;
    ta_program *program = lowering->program;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t arity = program->arity;
    bool by_list = ta_tree_by_list(lowering, &frame->node);
    if ((!by_list && values.count > arity) || arity + 3 > TA_MAX_OPERANDS ||
        !ta_address_definition(lowering->body, lowering->body->owner)) return 0;
    /* The environment: the frame's locals in scope (captures and the function's own, all cells), then
     * the names of the scopes around the call that none of them is ('u'). */
    ta_tree_eval_scope scope_storage = {.lowering = lowering, .entries = scope_storage.inline_entries,
        .capacity = TA_TREE_EVAL_INITIAL_NAMES};
    ta_tree_eval_scope *scope = &scope_storage;
    uint32_t offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        const ta_tree_local *local = &lowering->locals[i];
        if (local->binding == TA_RESOLVE_NONE) continue;
        const ta_resolved_binding *binding = &resolved->bindings[local->binding];
        /* A block's binding the call is not inside, which a later name of the same spelling may be. */
        const ta_resolved_scope *home = &resolved->scopes[binding->scope];
        if (offset < home->start || offset >= home->end) continue;
        /* A class's private name the code may use ('p'): its symbol's cell, which the code's own class
         * around it takes for its name (linked.c, ta_direct_head). */
        bool private_name = ta_tree_private_binding(binding);
        if (private_name && !local->cell) continue;
        uint8_t kind = private_name ? 'p' : !local->cell ? 'u' : binding->kind == TA_BIND_CONST || binding->kind == TA_BIND_SELF ||
            binding->kind == TA_BIND_IMPORT ? 'c' : 'l';
        if (!ta_tree_eval_name(scope, &(ta_tree_eval_entry){binding->name, kind, local->slot, false})) return 0;
    }
    uint32_t inner = TA_RESOLVE_NONE;
    for (uint32_t i = 0; i < resolved->scope_count; ++i)
        if (resolved->scopes[i].start <= offset && offset < resolved->scopes[i].end &&
            (inner == TA_RESOLVE_NONE || resolved->scopes[i].start >= resolved->scopes[inner].start)) inner = i;
    for (uint32_t at = inner; at != TA_RESOLVE_NONE; at = resolved->scopes[at].parent)
        for (uint32_t b = resolved->scopes[at].first_binding; b != TA_RESOLVE_NONE; b = resolved->bindings[b].next) {
            /* A script's top-level binding is the realm's: eval code reads it by its name. Code compiled
             * at run time has no module scope of its own: its names (main) are the wrapper's (linked.c). */
            if (ta_tree_script_binding(lowering, b) || ta_tree_private_binding(&resolved->bindings[b]) ||
                (resolved->scopes[at].kind == TA_SCOPE_MODULE &&
                 (lowering->compilation->wrapped.eval || lowering->compilation->wrapped.body_close != 0))) continue;
            ta_tree_eval_binding module;
            ta_tree_eval_entry entry = {resolved->bindings[b].name, 'u', 0, true};
            if (ta_tree_eval_module(lowering, b, &module))
                entry = (ta_tree_eval_entry){entry.name, module.writable ? 'm' : 'n', module.operand, true};
            if (!ta_tree_eval_name(scope, &entry)) return 0;
        }
    /* The frame's names the code may read as an arrow here does (ta_eval_frame_names), each a cell: the
     * function's own when it keeps one (an arrow's, a derived constructor's this, whose dead zone the
     * code then sees), else a new one holding the value, which nothing rebinds. A name the function
     * does not have gets no line, and code naming super there is an early error. */
    uint32_t frame_cells[TA_EVAL_FRAME_NAMES] = {0};
    if (!ta_tree_eval_frame_cells(lowering, frame_cells)) return 0;
    for (uint32_t which = 0; which < TA_EVAL_FRAME_NAMES; ++which)
        if (frame_cells[which] != 0 &&
            !ta_tree_eval_name(scope, &(ta_tree_eval_entry){ta_text(ta_eval_frame_names[which]), 'f', which, true})) return 0;
    /* The code's import() calls its source's importer ($tinyscript$import, ta_tree_eval_importer), in a
     * cell of its own; eval code's own direct eval passes on the one its caller gave it, a name in scope. */
    static const uint32_t importer_slot = UINT32_MAX;
    if (program->eval_imports && !program->linked &&
        !ta_tree_eval_name(scope, &(ta_tree_eval_entry){ta_text("$tinyscript$import"), 'c', importer_slot, true})) return 0;
    /* The records: one line per name, its kind, for a module binding its operand in decimal and a
     * comma, then the name. */
    size_t bytes = 1;
    for (uint32_t i = 0; i < scope->count; ++i) bytes += scope->entries[i].name.length + 2 + 11;
    uint8_t *text = ta_allocate(program->scratch, bytes, 1);
    if (text == NULL) {
        lowering->ir.failed = lowering->ir.exhausted = true;
        return 0;
    }
    size_t length = 0;
    for (uint32_t i = 0; i < scope->count; ++i) {
        text[length++] = scope->entries[i].kind;
        if (scope->entries[i].kind == 'm' || scope->entries[i].kind == 'n') {
            length += ta_tree_eval_decimal(text + length, scope->entries[i].slot);
            text[length++] = ',';
        }
        ta_copy(text + length, scope->entries[i].name.data, scope->entries[i].name.length);
        length += scope->entries[i].name.length;
        text[length++] = '\n';
    }
    uint32_t records;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = (ta_literal){
            .kind = TA_WORD, .text = {text, length}}}, &records)) return 0;
    /* The callee and the arguments, kept: each is read by the branch the callee picks. */
    uint32_t kept[TA_MAX_OPERANDS], steps[TA_MAX_OPERANDS + 3], step = 0;
    uint32_t callee_local = ta_tree_temporary(lowering, TA_DYNAMIC);
    uint32_t list_local = UINT32_MAX;
    if (callee_local == UINT32_MAX) return 0;
    steps[step++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee_local, .variable = TA_DYNAMIC, .value = callee});
    if (by_list) {
        tinyparse_tree_cursor_storage arguments;
        if (!ta_tree_argument_node(lowering, &frame->node, &arguments)) return 0;
        list_local = ta_tree_temporary(lowering, TA_ARRAY);
        if (list_local == UINT32_MAX) return 0;
        uint32_t build = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        ta_ir_children none = {0};
        ta_ir_attach(ir, build, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list_local, .variable = TA_ARRAY,
            .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY,
                .site = site, .arguments = none})}));
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
        uint32_t next = 0;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
        do {
            ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
            if (!ta_tree_argument_symbol(symbol)) continue;
            if (next == values.count) return 0;
            uint32_t value = values.nodes[next++];
            uint8_t type = ir->nodes[value].type;
            if (symbol == TA_GRAMMAR_spread_element) {
                uint32_t spread = ta_tree_spread(lowering, &(ta_tree_spread_request){list_local, value, site});
                if (spread == 0) return 0;
                ta_ir_attach(ir, build, spread);
                continue;
            }
            if (!ta_tree_operand(type)) return 0;
            uint32_t appended[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list_local, .type = TA_ARRAY}),
                                    type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site)};
            ta_ir_attach(ir, build, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = list_local, .variable = TA_ARRAY,
                .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY,
                    .site = site, .arguments = {appended, 2}})}));
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        if (next != values.count) return 0;
        steps[step++] = build;
    } else {
        for (uint32_t i = 0; i < values.count; ++i) {
            uint32_t value = values.nodes[i];
            uint8_t type = ir->nodes[value].type;
            if (!ta_tree_operand(type)) return 0;
            kept[i] = ta_tree_temporary(lowering, TA_DYNAMIC);
            if (kept[i] == UINT32_MAX) return 0;
            steps[step++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept[i], .variable = TA_DYNAMIC,
                .value = type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site)});
        }
    }
    /* The environment closure: the function's own code (never called through it); its cells the
     * records and the source, then the bindings' in the records' order. It is the call's one argument,
     * which every program's calls are wide enough for. */
    uint32_t cells = 2;
    for (uint32_t i = 0; i < scope->count; ++i) cells += ta_tree_eval_cell(scope->entries[i].kind);
    uint32_t environment = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW,
        .type = TA_FUNCTION, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)(TA_FIRST_GUEST_SLOT + lowering->body->owner)),
        ta_tree_word(ir, (int32_t)cells)}, 2}});
    uint32_t first_arg = by_list ?
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list_local,
                .type = TA_ARRAY}), site), ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0.0}), site)}, 2}}) :
        values.count ? ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[0], .type = TA_DYNAMIC}) : ta_tree_undefined(ir);
    uint32_t parts[2] = {ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)records, .type = TA_STRING}), site),
        first_arg};
    for (uint32_t i = 0; i < 2; ++i) {
        uint32_t cell = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
            .arguments = {&parts[i], 1}});
        environment = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {(uint32_t[]){environment, cell}, 2}});
    }
    for (uint32_t i = 0; i < scope->count; ++i) {
        if (!ta_tree_eval_cell(scope->entries[i].kind)) continue;
        uint32_t importer = scope->entries[i].slot == importer_slot && scope->entries[i].kind == 'c' ? ta_tree_eval_importer(lowering, site) : 0;
        uint32_t cell = scope->entries[i].kind == 'f' ? frame_cells[scope->entries[i].slot] :
            importer != 0 ? ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CELL_NEW,
                .type = TA_BOOLEAN, .arguments = {&importer, 1}}) :
            scope->entries[i].slot == importer_slot ? 0 : ta_tree_local_cell(lowering, scope->entries[i].slot);
        if (cell == 0) return 0;
        environment = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {(uint32_t[]){environment, cell}, 2}});
    }
    /* this as the receiver, unless the code reads it through its cell: a derived constructor's this
     * may still be in its dead zone. */
    uint32_t this_value = frame_cells[TA_EVAL_FRAME_THIS] != 0 ? ta_tree_undefined(ir) : ta_tree_this_value(lowering, site);
    if (this_value == 0) return 0;
    if (ir->nodes[this_value].type != TA_DYNAMIC) this_value = ta_ir_box(ir, this_value, site);
    uint32_t direct[TA_MAX_OPERANDS + 3], other[TA_MAX_OPERANDS + 3];
    direct[0] = this_value;
    direct[1] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_DIRECT_EVAL,
        .type = TA_DYNAMIC});
    if (arity < 1) return 0;
    direct[2] = ta_ir_box(ir, environment, site);
    uint32_t direct_call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
        .type = TA_DYNAMIC, .site = site, .arguments = {direct, 3}});
    uint32_t other_call = 0;
    if (by_list) {
        uint32_t length_local = ta_tree_temporary(lowering, TA_BOOLEAN);
        if (length_local == UINT32_MAX) return 0;
        uint32_t boxed = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list_local, .type = TA_ARRAY}), site);
        uint32_t set_len = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = length_local, .variable = TA_BOOLEAN,
            .value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){boxed, ta_tree_word(ir, (int32_t)arity),
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee_local, .type = TA_DYNAMIC})}, 3}})});
        other[0] = ta_tree_undefined(ir);
        other[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee_local, .type = TA_DYNAMIC});
        for (uint32_t lane = 0; lane < arity; ++lane) {
            uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
                .site = site, .arguments = {(uint32_t[]){ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = list_local,
                    .type = TA_ARRAY}), site), ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)lane}), site)}, 2}});
            uint32_t supplied = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_GT_S, .type = TA_BOOLEAN,
                .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length_local, .type = TA_BOOLEAN}), .right = ta_tree_word(ir, (int32_t)lane)});
            uint32_t absent = ta_tree_undefined(ir);
            other[2 + lane] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = supplied,
                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&read, 1}}),
                .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&absent, 1}})});
        }
        other[2 + arity] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = length_local, .type = TA_BOOLEAN});
        uint32_t dispatch = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
            .frame = TA_IR_CALL_FRAME, .type = TA_DYNAMIC, .site = site, .arguments = {other, arity + 3}});
        other_call = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){set_len, dispatch}, 2}});
    } else {
        other[0] = ta_tree_undefined(ir);
        other[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee_local, .type = TA_DYNAMIC});
        for (uint32_t index = 0; index < values.count; ++index)
            other[2 + index] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept[index], .type = TA_DYNAMIC});
        other_call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
            .type = TA_DYNAMIC, .site = site, .arguments = {other, values.count + 2}});
    }
    uint32_t realm = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee_local, .type = TA_DYNAMIC}),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_GLOBAL_EVAL,
            .type = TA_DYNAMIC})});
    steps[step++] = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .site = site, .condition = realm,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&direct_call, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&other_call, 1}})});
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, step}});
}

/* The head or tail of the chain that names what the call tail at node calls, the last before it (f
 * of f(x), .m of o.m(x)), in node; false when there is none. */
static bool ta_tree_callee_node(const ta_tree_lowering *lowering, const ta_tree_frame *chain, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = chain->node;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    bool found = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return false;
    do {
        if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&child) >= start) break;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&child);
        if (symbol == TA_GRAMMAR_call_tail || ta_field(lowering->syntax, (tinyparse_tree_cursor *)&child) == TA_GRAMMAR_FIELD_head) {
            *node = child;
            found = true;
        }
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
    return found;
}

/* Where a call of a value reports a callee that is not callable, as V8 does: at the callee's name
 * when it is one (f(x) at f, o.m(x) at m), else at the call's tail (o[k](x) and g()() at their (,
 * a tag's call at its template). */
static uint32_t ta_tree_callee_site(ta_tree_lowering *lowering, const ta_tree_frame *chain, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage previous = frame->node, property;
    if (!ta_tree_callee_node(lowering, chain, &previous)) return 0;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&previous);
    if (symbol == TA_GRAMMAR_identifier) return ta_tree_site(lowering, &previous);
    property = previous;
    if (symbol == TA_GRAMMAR_call_tail && ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return ta_tree_site(lowering, &property);
    return 0;
}

/* The closure a call names when it is a stable captured callee's (ta_stable_closures): the chain's
 * head an identifier, the frame its first tail, a plain call with an argument list (not optional,
 * not tagged), and no spread. Its one-based id, or 0. */
static uint32_t ta_tree_stable_call(ta_tree_lowering *lowering, const ta_tree_frame *chain, const ta_tree_frame *frame)
{
    const ta_resolved_source *resolved = lowering->resolved;
    tinyparse_tree_cursor_storage head = chain->node, opening = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        !ta_tree_first_call(lowering, chain, frame) || !ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&opening) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&opening) != TA_GRAMMAR_arguments ||
        ta_tree_by_list(lowering, &frame->node)) return 0;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&head);
    uint32_t call = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count, sizeof *resolved->calls}, start);
    if (call == TA_RESOLVE_NONE) return 0;
    const ta_resolved_call *entry = &resolved->calls[call];
    if (entry->construct || entry->optional || entry->tagged || entry->direct_eval || entry->reference >= resolved->reference_count)
        return 0;
    uint32_t binding = resolved->references[entry->reference].binding;
    return binding < resolved->binding_count ? resolved->bindings[binding].closure : 0;
}

static uint32_t ta_tree_value_call(ta_tree_lowering *lowering, ta_tree_frame *chain, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    uint32_t member_definition = chain->member_definition;
    uint32_t member_call = chain->call;
    chain->member_definition = 0;
    chain->call = TA_RESOLVE_NONE;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    tinyparse_tree_cursor_storage opening = frame->node;
    ta_tree_dispatch_target target = {.site = ta_tree_tail_first(lowering, (tinyparse_tree_cursor *)&opening) &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&opening) == TA_GRAMMAR_template_string ? 0 :
        ta_tree_callee_site(lowering, chain, frame)};
    if (chain->state[0] != 0 && (chain->state[0] & TA_TREE_KEPT_RECEIVER) == 0 && ta_tree_reflect_construct_call(lowering, chain, frame)) {
        /* The receiver, the global Reflect, is read for nothing: Reflect.construct is no value here. */
        chain->state[0] = 0;
        return ta_tree_reflect_construction(lowering, frame);
    }
    if ((chain->state[0] & TA_TREE_KEPT_RECEIVER) != 0) {
        /* o.m?.(arguments): the method read and tested, which keeps the receiver, before the receiver
         * is read: the dispatch evaluates the receiver first. */
        uint32_t callee = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (callee == UINT32_MAX) return 0;
        uint32_t tested = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = callee, .variable = TA_DYNAMIC,
            .value = lowering->values[chain->values]});
        target.receiver = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){tested,
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = chain->state[0] & ~(uint32_t)TA_TREE_KEPT_RECEIVER,
                .type = TA_DYNAMIC})}, 2}});
        target.callee = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = callee, .type = TA_DYNAMIC});
        chain->state[0] = 0;
    } else if (chain->state[0] != 0) {
        uint32_t receiver = lowering->values[chain->values];
        uint8_t receiver_type = ir->nodes[receiver].type;
        if (receiver_type == TA_VOID || receiver_type == TA_IR_NEVER) receiver_type = TA_DYNAMIC;
        uint32_t kept = ta_tree_temporary(lowering, receiver_type);
        if (kept == UINT32_MAX) return 0;
        target.receiver = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept, .variable = receiver_type,
            .value = receiver});
        lowering->values[chain->values] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = receiver_type});
        target.callee = ta_tree_member_read(lowering, chain, site);
        chain->state[0] = 0;
    } else {
        target.receiver = ta_tree_undefined(ir);
        target.callee = lowering->values[chain->values];
        if (!ta_tree_operand(ir->nodes[target.callee].type)) return 0;
        if (ta_tree_direct_eval(lowering, chain) && ta_tree_first_call(lowering, chain, frame)) {
            if (ir->nodes[target.callee].type != TA_DYNAMIC) target.callee = ta_ir_box(ir, target.callee, site);
            /* At a script's top level a direct eval sees what an indirect one does (strict: no frame,
             * the script's bindings by name, the global this): a call of eval as a value. At a
             * module's, its bindings are out of reach: refused where it runs. */
            if (lowering->function != TA_RESOLVE_NONE) return ta_tree_direct_eval_call(lowering, frame, target.callee);
            const ta_tinyscript_compile_request *request = lowering->compilation->request;
            bool script = false;
            for (uint32_t i = 0; i < request->script_count; ++i) script |= request->scripts[i].source == lowering->place->source_index;
            if (!script)
                return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PLANNED_GLOBAL,
                    .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, TA_PLANNED_DIRECT_EVAL)}, 1}});
            /* Inside a block, the block's bindings are in scope too: the code gets them as a
             * function's (ta_tree_eval_zones kept them in cells); and the code's import() its
             * script's importer. */
            if (ta_tree_block_bindings(lowering, &frame->node) || lowering->program->eval_imports)
                return ta_tree_direct_eval_call(lowering, frame, target.callee);
        }
        target.closure = ta_tree_stable_call(lowering, chain, frame);
    }
    if (member_definition != 0) {
        ta_tree_call_selection call = {
            .frame = frame,
            .definition = member_definition - 1,
            .receiver = target.receiver,
            .callee = target.callee,
            .arguments = ta_tree_values(lowering, frame),
            .site = site,
            .dispatch_site = target.site,
            .closure = target.closure,
            .call = member_call,
            .member = true,
            .optional = chain->state[2] != 0,
        };
        return ta_tree_select_call(lowering, &call);
    }
    return ta_tree_dispatch(lowering, frame, target);
}

static bool ta_tree_tail_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_tree_frame *chain = ta_tree_chain(lowering);
    if (chain == NULL && (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).state[1] == TA_TREE_CHAIN_MATH)
        return ta_tree_math_leave(lowering, frame);
    if (chain == NULL) {
        /* A direct call's tail: the call, made here; the chain reads its value from now on. */
        ta_tree_frame *direct = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
        if (direct->state[1] == TA_TREE_CHAIN_LIBRARY) {
            /* A library call's member tail (JSON.parse's .parse): its call is the next tail. */
            tinyparse_tree_cursor_storage arguments = frame->node;
            if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return values.count == 0;
            if (!ta_tree_library_call(lowering, frame, direct->state[0])) return false;
        } else if (direct->state[1] == TA_TREE_CHAIN_STATIC) {
            tinyparse_tree_cursor_storage arguments = frame->node;
            if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return values.count == 0;
            if (!ta_tree_static_leave(lowering, frame, direct->state[0])) return false;
        } else if (direct->state[1] != TA_TREE_CHAIN_DIRECT || !ta_tree_call_leave(lowering, frame, direct->state[0])) return false;
        direct->state[0] = 0;
        direct->state[1] = TA_TREE_CHAIN_VALUE;
        direct->state[2] = 0;
        direct->call = 0;
        direct->callback_formal = NULL;
        return true;
    }
    if (frame->state[0] == 0) return values.count == 0; /* A member read on entering. */
    if (frame->state[0] == 1) { /* A computed key: a scalar, or a symbol boxed (o[Symbol.species]). */
        if (values.count != 1) return false;
        uint32_t key = values.nodes[0];
        uint8_t type = lowering->ir.nodes[key].type;
        /* A key that gives no value (o[f()], f returning nothing; o[fail()], fail always throwing): it
         * runs, then undefined is the key. */
        if (type == TA_VOID || type == TA_IR_NEVER)
            key = ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
                .body = {(uint32_t[]){key, ta_tree_undefined(&lowering->ir)}, 2}});
        /* A symbol, and an object (o[key], ToPropertyKey: its conversion runs on the read's guest frame),
         * read as a tagged key. */
        else if (!ta_tree_scalar(type))
            key = ta_ir_box(&lowering->ir, key, ta_tree_site(lowering, &frame->node));
        tinyparse_tree_cursor_storage index = frame->node;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_index, &index)) return false;
        return ta_tree_scalar(lowering->ir.nodes[key].type) && ta_tree_member(lowering, frame, (ta_tree_member_key){
            .key = key, .field = ta_hint_member_field(&(ta_hint_member_query){.syntax = lowering->syntax,
                .resolved = lowering->resolved, .facts = lowering->place->source, .text = lowering->text, .chain = &chain->node,
                .tail = &frame->node, .property = &index, .numeric_index = lowering->ir.nodes[key].type == TA_NUMBER})});
    }
    uint32_t call = (chain->state[0] & TA_TREE_COLLECTION_METHOD) != 0 ? ta_tree_collection_call(lowering, chain, frame) :
        ta_tree_value_call(lowering, chain, frame);
    lowering->values[chain->values] = call;
    return call != 0;
}

/* A temporary's word: a count or an address the lowering keeps. */
static uint32_t ta_tree_word_local(ta_ir *ir, uint32_t slot)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_BOOLEAN});
}

/* The next sibling of the node at cursor, and its first child: false when either is missing. */
static bool ta_tree_next_non_trivia(const ta_syntax *syntax, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    do if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    while (ta_trivia_symbol(ta_symbol(syntax, cursor)));
    return true;
}

/* Whether the node is input[0], input an arguments main's parameter: the command line's first argument. */
static bool ta_tree_input_argument(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const ta_function *function = lowering->body->function;
    const ta_syntax *syntax = lowering->syntax;
    tinyparse_tree_cursor_storage head = *node, tail, first;
    if (!function->arguments_main || ta_symbol(syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_member_or_call ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier ||
        !ta_tree_name_is(lowering, &head, function->parameters[0]) || ta_tree_resolve(lowering, &head).kind != TA_TREE_NAME_NONE)
        return false;
    tail = head;
    if (!ta_tree_next_non_trivia(syntax, &tail) || ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail ||
        ta_tree_next_non_trivia(syntax, &tail)) return false;
    tail = head;
    if (!ta_tree_next_non_trivia(syntax, &tail)) return false;
    first = tail;
    if (!ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_LEFT_BRACKET ||
        !ta_tree_next_non_trivia(syntax, &first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_number ||
        !ta_equal(ta_tree_text(lowering, &first), ta_text("0")) ||
        !ta_tree_next_non_trivia(syntax, &first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_RIGHT_BRACKET ||
        ta_tree_next_non_trivia(syntax, &first)) return false;
    return true;
}

/* A literal's test of the command line's first argument, /re/.test(input[0]) in an arguments main:
 * the pattern's DFA (ta_compile_regex) run over the input's bytes in memory, as a boolean, with no
 * RegExp object. The input is its length at TA_INPUT_ADDRESS, then its bytes; the automaton's
 * classes, transitions and accepting states are tables in the image's data. ta_collect_regexes
 * leaves such a literal out of the RegExp objects, so any other shape is refused. */
static bool ta_tree_input_match(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    const ta_syntax *syntax = lowering->syntax;
    tinyparse_tree_cursor_storage head = frame->node, tail, first, argument;
    ta_literal token;
    ta_regex_request request;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    tail = head;
    /* .test, then (input[0]) as the chain's last tail. */
    if (!ta_tree_next_non_trivia(syntax, &tail) || ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) return false;
    first = tail;
    if (!ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT ||
        !ta_tree_next_non_trivia(syntax, &first) || !ta_tree_name_is(lowering, &first, ta_text("test")) ||
        ta_tree_next_non_trivia(syntax, &first)) return false;
    if (!ta_tree_next_non_trivia(syntax, &tail) || ta_symbol(syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) return false;
    first = tail;
    if (!ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&first) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments ||
        ta_tree_next_non_trivia(syntax, &first)) return false;
    argument = first;
    if (ta_tree_next_non_trivia(syntax, &tail) ||
        !ta_tree_first_token_child(syntax, (tinyparse_tree_cursor *)&argument) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&argument) != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
        !ta_tree_next_non_trivia(syntax, &argument) || !ta_tree_input_argument(lowering, &argument))
        return false;
    tinyparse_tree_cursor_storage close = argument;
    if (!ta_tree_next_non_trivia(syntax, &close) ||
        ta_symbol(syntax, (tinyparse_tree_cursor *)&close) != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
        ta_tree_next_non_trivia(syntax, &close)) return false;
    if (!ta_tree_literal(lowering, &head, &token) || token.kind != TA_LITERAL_REGEX || !ta_regex_literal(token.text, &request) ||
        (request.flags & ~(uint32_t)TA_REGEXP_IGNORE_CASE)) return false;
    ta_regex_table table;
    if (!ta_compile_regex((ta_regex_request){request.pattern, request.ignore_case, false, 0}, &lowering->program->data, &table) ||
        table.width == 0) return false;
    lowering->program->export_memory = true;
    lowering->program->input_memory = true;
    uint32_t position = ta_tree_temporary(lowering, TA_BOOLEAN), state = ta_tree_temporary(lowering, TA_BOOLEAN);
    uint32_t length = ta_tree_temporary(lowering, TA_BOOLEAN);
    if (position == UINT32_MAX || state == UINT32_MAX || length == UINT32_MAX) return false;
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t accepted = ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD8_U, .type = TA_BOOLEAN,
        .address = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
            .left = ta_tree_word(ir, (int32_t)table.accepting), .right = ta_tree_word_local(ir, state)})});
    uint32_t unit = ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD8_U, .type = TA_BOOLEAN,
        .address = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
            .left = ta_tree_word(ir, (int32_t)(TA_INPUT_ADDRESS + 4)), .right = ta_tree_word_local(ir, position)})});
    uint32_t column = ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD8_U, .type = TA_BOOLEAN,
        .address = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
            .left = ta_tree_word(ir, (int32_t)table.classes), .right = unit})});
    uint32_t row = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_MUL, .type = TA_BOOLEAN,
        .left = ta_tree_word_local(ir, state), .right = ta_tree_word(ir, (int32_t)table.width)});
    uint32_t cell = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
        .left = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN, .left = row, .right = column}),
        .right = ta_tree_word(ir, (int32_t)table.transitions)});
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID, .site = site});
    uint32_t again = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID, .site = site});
    uint32_t body[5], count = 0;
    /* A pattern that can end anywhere accepts as soon as it reaches an accepting state. */
    if (!table.end_only) body[count++] = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done, .condition = accepted});
    body[count++] = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done, .condition = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_I32_GE_U, .type = TA_BOOLEAN, .left = ta_tree_word_local(ir, position), .right = ta_tree_word_local(ir, length)})});
    body[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = state, .variable = TA_BOOLEAN,
        .value = ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD8_U, .type = TA_BOOLEAN, .address = cell})});
    body[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = position, .variable = TA_BOOLEAN,
        .value = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
            .left = ta_tree_word_local(ir, position), .right = ta_tree_word(ir, 1)})});
    body[count++] = ta_ir_br(ir, (ta_ir_br_fields){.label = again});
    ta_ir_attach_all(ir, again, (ta_ir_children){body, count});
    ta_ir_attach(ir, done, again);
    uint32_t steps[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = length, .variable = TA_BOOLEAN,
            .value = ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD, .type = TA_BOOLEAN,
                .address = ta_tree_word(ir, (int32_t)TA_INPUT_ADDRESS)})}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = position, .variable = TA_BOOLEAN, .value = ta_tree_word(ir, 0)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = state, .variable = TA_BOOLEAN, .value = ta_tree_word(ir, 0)}),
        done,
        ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_IR_OP_I32_LOAD8_U, .type = TA_BOOLEAN,
            .address = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_ADD, .type = TA_BOOLEAN,
                .left = ta_tree_word(ir, (int32_t)table.accepting), .right = ta_tree_word_local(ir, state)})}),
    };
    frame->visit = TA_TREE_NONE;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .site = site,
        .body = {steps, sizeof steps / sizeof steps[0]}}));
}

/* The expression parentheses or a trivia-preserved sequence hold alone: false for a comma. */
static bool ta_tree_parenthesized_only(const ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage inner = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&inner;
    bool parentheses = ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_parenthesized_expression;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || ta_trivia_symbol(ta_symbol(lowering->syntax, cursor)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    tinyparse_tree_cursor_storage close = inner;
    do if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&close)) {
        if (parentheses) return false;
        *node = inner;
        return true;
    }
    while (ta_trivia_symbol(ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&close)));
    if (!parentheses || ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&close) != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS) return false;
    *node = inner;
    return true;
}

/* Whether the chain is a direct eval (13.3.6.1): the global eval, by its bare name, called first. The
 * name may stand in parentheses, which keep its reference: (eval)(x) is direct, (0, eval)(x) not. */
static bool ta_tree_direct_eval(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    tinyparse_tree_cursor_storage name = head;
    while (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_parenthesized_expression ||
           ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name) == TA_GRAMMAR_expression_sequence)
        if (!ta_tree_parenthesized_only(lowering, &name)) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t call = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count, sizeof *resolved->calls},
        tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&name));
    if (call == TA_RESOLVE_NONE || !resolved->calls[call].direct_eval ||
        ta_tree_resolve(lowering, &name).kind != TA_TREE_NAME_NONE || ta_tree_module_name(lowering, &name).kind != TA_TREE_NAME_NONE ||
        ta_tree_session_name(lowering, ta_text("eval")).kind == TA_TREE_NAME_SESSION) return false;
    return true;
}

/* A chain on super: its first tails lowered by the classes (ta_tree_super_chain), their value the
 * chain's first; the tails after them are any value's (super.a?.b, super().x). */
static bool ta_tree_super_value(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_tree_super_rest rest = {0};
    uint32_t value = ta_tree_super_chain(lowering, &frame->node, &rest);
    frame->visit = TA_TREE_NONE;
    frame->state[0] = 0;
    frame->state[1] = 0;
    if (value == 0) return false;
    if (rest.end != 0) {
        frame->visit = TA_TREE_CHILDREN;
        frame->state[1] = TA_TREE_CHAIN_VALUE;
        lowering->super_skip_end = rest.end;
    }
    /* super.x`t` and super.x?.().y call the property read with super's this (ta_tree_value_call). */
    if (rest.receiver != UINT32_MAX) frame->state[0] = TA_TREE_KEPT_RECEIVER | rest.receiver;
    return ta_tree_push(lowering, value);
}

static bool ta_tree_chain_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t logged = ta_tree_arguments_log(lowering, &frame->node);
    if (logged == 0) logged = ta_tree_namespace_new(lowering, &frame->node);
    if (logged != 0) { frame->visit = TA_TREE_NONE; frame->state[0] = 0; frame->state[1] = 0; return ta_tree_push(lowering, logged); }
    tinyparse_tree_cursor_storage first = frame->node; /* super's chains are the classes' (lower-tree-class.c). */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &first) && ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_kw_super)
        return ta_tree_super_value(lowering, frame);
    if (ta_tree_call_enter(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_DIRECT;
        return true;
    }
    if (ta_tree_library_callee(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_LIBRARY;
        return true;
    }
    if (ta_tree_static_enter(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_STATIC;
        return true;
    }
    if (ta_tree_math_enter(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_MATH;
        return true;
    }
    /* A const or declare enum's member: its constant (lower-tree-enum.c). */
    uint32_t folded;
    if (ta_tree_enum_fold(lowering, &frame->node, &folded)) {
        frame->visit = TA_TREE_NONE;
        frame->state[0] = 0;
        frame->state[1] = 0;
        if (folded != 0 && lowering->enum_skip_link != 0) { /* A longer chain: on from the constant. */
            frame->visit = TA_TREE_CHILDREN;
            frame->state[1] = TA_TREE_CHAIN_VALUE;
        }
        return folded != 0 && ta_tree_push(lowering, folded);
    }
    frame->state[0] = 0;
    frame->state[1] = TA_TREE_CHAIN_VALUE;
    tinyparse_tree_cursor_storage head = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) == TA_GRAMMAR_regex && lowering->body->function->arguments_main &&
        ta_tree_input_match(lowering, frame)) return true;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return true;
    /* A global, a module binding (Math.max, console.log, Number(x)) or a top-level function as a
     * value (its one closure, ta_tree_function_value) is read as ta_tree_read reads it, and its
     * members and calls are the generic ones. */
    ta_tree_name name = ta_tree_resolve(lowering, &head);
    if (name.kind == TA_TREE_NAME_FUNCTION) {
        /* f<T> and f!: TypeScript's tails erase, and the function is read as the name alone reads it.
         * Any other tail (f.helper, f.call(...)) takes the generic path below. */
        tinyparse_tree_cursor_storage tail = frame->node;
        bool erased_only = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail);
        while (erased_only) {
            if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) == TA_GRAMMAR_call_tail) {
                tinyparse_tree_cursor_storage erased = tail;
                ta_grammar_symbol opening = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&erased) ?
                    ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&erased) : TA_GRAMMAR_SYMBOL_COUNT;
                if (opening != TA_GRAMMAR_non_null_bang && opening != TA_GRAMMAR_type_arguments_instantiation) erased_only = false;
            }
            if (!tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail)) break;
        }
        if (erased_only) {
            frame->visit = TA_TREE_FIELD;
            frame->field = TA_GRAMMAR_FIELD_head;
            return true;
        }
    }
    return true;
}

/* A chain of a value leaves one value, its last tail's. */
static bool ta_tree_chain_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    /* A member target's chain (ta_tree_reference_tail): its object and its last key, both left. */
    if (frame->state[0] != 0 && frame->state[2] == 0 && lowering->reference_end != 0 && lowering->reference_use == 0 &&
        frame == &(*ta_tree_frame_at(lowering, lowering->reference_frame)) && lowering->value_count == frame->values + 1) {
        uint32_t object = lowering->values[frame->values], key = frame->state[0];
        frame->state[0] = 0;
        return object != 0 && ta_tree_push(lowering, object) && ta_tree_push(lowering, key);
    }
    if (lowering->reference_use != 0 && frame->state[0] != 0 && (frame->state[0] & TA_TREE_FLAGS) == 0 &&
        lowering->reference_end != 0 && frame == &(*ta_tree_frame_at(lowering, lowering->reference_frame)) &&
        lowering->value_count == frame->values + 1) {
        /* The target used where its chain ends, inside the chain's block, which a short circuit
         * leaves with undefined: delete a?.b deletes, (a?.b)() reads the method and keeps a. */
        ta_ir *ir = &lowering->ir;
        uint32_t site = ta_tree_site(lowering, &frame->node), made;
        if (lowering->reference_use == TA_TREE_REFERENCE_METHOD) {
            uint32_t receiver = ta_tree_temporary(lowering, TA_DYNAMIC);
            if (receiver == UINT32_MAX) return false;
            lowering->values[frame->values] = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = receiver,
                .variable = TA_DYNAMIC, .value = lowering->values[frame->values]});
            lowering->reference_receiver = receiver;
            made = ta_tree_member_read(lowering, frame, site);
            frame->state[0] = 0;
        } else {
            uint32_t sides[3] = {lowering->values[frame->values], frame->state[0], ta_tree_word(ir, 1)};
            frame->state[0] = 0;
            for (unsigned i = 0; i < 2; ++i) {
                uint8_t type = ir->nodes[sides[i]].type;
                if (!ta_tree_operand(type) || (type != TA_DYNAMIC && (sides[i] = ta_ir_box(ir, sides[i], site)) == 0)) return false;
            }
            made = ta_ir_box(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_DELETE,
                .type = TA_BOOLEAN, .site = site, .arguments = {sides, 3}}), site);
        }
        if (made == 0) return false;
        if (frame->state[2] == 0) return ta_tree_push(lowering, made);
        ta_ir_attach(ir, frame->state[2], made);
        return ta_tree_push(lowering, frame->state[2]);
    }
    if (frame->state[0] != 0 || lowering->value_count != frame->values + 1 || lowering->values[frame->values] == 0) return false;
    uint32_t value = lowering->values[frame->values];
    if (frame->state[2] == 0) return ta_tree_push(lowering, value);
    /* An optional chain: its block, which its guards leave with undefined, ends with the value. */
    ta_ir *ir = &lowering->ir;
    if (!ta_tree_operand(ir->nodes[value].type) || (value = ta_ir_box(ir, value, ta_tree_site(lowering, &frame->node))) == 0)
        return false;
    ta_ir_attach(ir, frame->state[2], value);
    return ta_tree_push(lowering, frame->state[2]);
}

/* new C and new C(arguments) (13.3.5): the collections' constructors with no arguments are their
 * intrinsics; any other constructor is evaluated once, as both the target and new.target, and
 * called through the construct driver (the call site UINT32_MAX) with the arguments boxed and
 * undefined up to the image's frame width, and the count. */
static const struct {
    const char *name;
    uint16_t intrinsic;
    uint8_t type;
} ta_tree_collections[] = {
    {"Map", TA_INTRINSIC_MAP_NEW, TA_MAP},
    {"Set", TA_INTRINSIC_SET_NEW, TA_SET},
    {"WeakMap", TA_INTRINSIC_WEAK_MAP_NEW, TA_WEAK_MAP},
    {"WeakSet", TA_INTRINSIC_WEAK_SET_NEW, TA_WEAK_SET},
};

static bool ta_tree_new_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage constructor = frame->node, arguments = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_constructor, &constructor)) return false;
    /* An argument list with something in it (more than its parentheses) is not the empty one: a
     * collection's then runs its native constructor, which calls the prototype's adder per value
     * once it is not the intrinsic one (ta_collection_iterates). */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) {
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
        if (tinyparse_tree_cursor_goto_first_child(cursor))
            do {
                ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
                if (symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
                    symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment &&
                    symbol != TA_GRAMMAR_TOKEN_COMMA) return true;
            } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&constructor) != TA_GRAMMAR_identifier ||
        ta_tree_resolve(lowering, &constructor).kind != TA_TREE_NAME_NONE) return true;
    for (size_t row = 0; row < sizeof ta_tree_collections / sizeof ta_tree_collections[0]; ++row) {
        if (!ta_tree_name_is(lowering, &constructor, ta_text(ta_tree_collections[row].name))) continue;
        frame->visit = TA_TREE_NONE;
        frame->state[0] = (uint32_t)row + 1;
        return true;
    }
    return true;
}

static bool ta_tree_new_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    if (frame->state[0] != 0) { /* A collection's, chosen on entering. */
        size_t row = frame->state[0] - 1;
        return ta_tree_push(lowering, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = ta_tree_collections[row].intrinsic, .type = ta_tree_collections[row].type,
            .site = ta_tree_site(lowering, &frame->node)}));
    }
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t arity = lowering->program->arity, site = ta_tree_site(lowering, &frame->node);
    tinyparse_tree_cursor_storage list;
    if (values.count != 0 && ta_tree_by_list(lowering, &frame->node) && ta_tree_argument_node(lowering, &frame->node, &list)) {
        /* The target is evaluated once, both the constructor and new.target. */
        uint32_t target = ta_tree_operand(ir->nodes[values.nodes[0]].type) ? ta_ir_box(ir, values.nodes[0], site) : 0;
        return target != 0 && ta_tree_push(lowering, ta_tree_spread_dispatch(lowering, &(ta_tree_spread_call){&list,
            {values.nodes + 1, values.count - 1}, {target, target}, UINT32_MAX, site}));
    }
    if (values.count == 0 || values.count - 1 > arity || arity + 3 > TA_MAX_OPERANDS) return false;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    for (uint32_t index = 0; index < values.count; ++index)
        if (!ta_tree_operand(ir->nodes[values.nodes[index]].type)) return false;
    uint32_t target = ta_tree_temporary(lowering, TA_DYNAMIC);
    if (target == UINT32_MAX) return false;
    arguments[0] = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = target, .variable = TA_DYNAMIC,
        .value = ta_ir_box(ir, values.nodes[0], site)});
    arguments[1] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = target, .type = TA_DYNAMIC});
    for (uint32_t index = 1; index < values.count; ++index) arguments[1 + index] = ta_ir_box(ir, values.nodes[index], site);
    for (uint32_t index = values.count - 1; index < arity; ++index) arguments[2 + index] = ta_tree_undefined(ir);
    arguments[2 + arity] = ta_tree_word(ir, (int32_t)(values.count - 1));
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = UINT32_MAX,
        .type = TA_DYNAMIC, .site = site, .arguments = {arguments, arity + 3}}));
}

/* A template chunk's cooked string (13.2.8.6), or 0: with *invalid, for an escape that cooks to
 * nothing (\x0, \u{110000}, \01); without, for a short workspace. The chunk is cooked first into
 * scratch room enough for any text (a source byte gives at most one unit), so an invalid escape is
 * no error of the intern's. */
static uint32_t ta_tree_cooked(ta_tree_lowering *lowering, ta_bytes text, bool *invalid)
{
    ta_arena *scratch = lowering->program->scratch;
    size_t used = scratch->used, room = text.length * 2 + 2;
    uint8_t *units = ta_allocate(scratch, room, 2);
    *invalid = units != NULL && !ta_template_decode(text, &(ta_buffer){units, room, 0});
    scratch->used = used;
    uint32_t offset;
    if (units == NULL || *invalid || !ta_intern_string((ta_emitter){lowering->place, lowering->body},
        (ta_string_request){.literal = (ta_literal){.kind = TA_TEMPLATE_CHUNK, .text = text}}, &offset)) return 0;
    return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* A template's text between substitutions, cooked. An invalid escape is an early error in a
 * template that is not tagged (13.15.1 via 12.9.6). */
static uint32_t ta_tree_template_text(ta_tree_lowering *lowering, ta_bytes text, const tinyparse_tree_cursor_storage *node)
{
    bool invalid;
    uint32_t cooked = ta_tree_cooked(lowering, text, &invalid);
    if (invalid) return (void)ta_tree_early_error(lowering, node, "an invalid escape in a template literal"), 0;
    return cooked;
}

/* Parts of a template literal buffered for one n-ary string_join_N call: each dynamic substitution
 * converts with ToString as its child is evaluated, keeping conversions left to right between
 * substitutions' own side effects. */
typedef struct {
    uint32_t parts[TA_TREE_STRING_JOIN_MAX];
    uint32_t count, site;
    bool joined;
} ta_tree_template_join;

static bool ta_tree_template_push(ta_tree_lowering *lowering, ta_tree_template_join *join, uint32_t part)
{
    if (part == 0) return false;
    if (join->count == TA_TREE_STRING_JOIN_MAX) {
        uint32_t folded = ta_tree_string_join_chunk(lowering, &(ta_tree_string_join){
            .parts = join->parts, .count = join->count, .site = join->site, .text = true});
        if (folded == 0) return false;
        join->parts[0] = folded;
        join->count = 1;
        join->joined = true;
    }
    join->parts[join->count++] = part;
    return true;
}

uint32_t ta_tree_native(ta_tree_lowering *lowering, const ta_tree_native_call *call)
{
    ta_ir *ir = &lowering->ir;
    uint32_t arity = lowering->program->arity, arguments[TA_MAX_OPERANDS + 3];
    if (arity < call->count || arity + 3 > TA_MAX_OPERANDS) return 0;
    arguments[0] = ta_tree_undefined(ir);
    arguments[1] = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | call->native, .type = TA_DYNAMIC});
    for (uint32_t index = 0; index < call->count; ++index)
        arguments[2 + index] = call->values[index];
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = call->site, .arguments = {arguments, call->count + 2}});
}

/* A native's call made for its effect: its result dropped; 0 as ta_tree_native. */
static uint32_t ta_tree_native_dropped(ta_tree_lowering *lowering, const ta_tree_native_call *call)
{
    uint32_t value = ta_tree_native(lowering, call);
    return value == 0 ? 0 : ta_ir_drop(&lowering->ir, (ta_ir_drop_fields){.value = value});
}

uint32_t ta_tree_tagged_string(ta_tree_lowering *lowering, ta_literal literal, uint32_t site)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->place, lowering->body}, (ta_string_request){.literal = literal}, &offset)) return 0;
    return ta_ir_box(&lowering->ir, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset,
        .type = TA_STRING}), site);
}

/* Whether the template is a tag's: the template of its call tail. */
static bool ta_tree_tagged_template(const ta_tree_lowering *lowering)
{
    if (lowering->frame_count < 2) return false;
    const ta_tree_frame *tail = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    return tail->symbol == TA_GRAMMAR_call_tail && tail->field == TA_GRAMMAR_FIELD_template;
}

/* A tagged template's object (13.2.8.3, GetTemplateObject): made the first time its site runs and
 * kept in the site's module binding (ta_template_site, binding.c), the same object on every later
 * run. It is an array of the chunks' cooked strings (undefined for an invalid escape) with raw, an
 * array of their raw strings, as a property neither writable, enumerable nor configurable; both
 * frozen. */
static uint32_t ta_tree_template_object(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    uint32_t base = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    uint32_t site = ta_tree_site(lowering, &frame->node), text = 1;
    const ta_module_binding *binding = NULL;
    if (!lowering->program->linked) {
        for (const ta_module_binding *b = lowering->program->bindings; b && binding == NULL; b = b->next)
            if (b->source == lowering->place->source_index && b->begin == base && ta_equal(b->name, ta_template_site_name)) binding = b;
    }
    ta_bytes whole = ta_tree_text(lowering, &frame->node);
    uint32_t cooked = ta_tree_temporary(lowering, TA_ARRAY), raw = ta_tree_temporary(lowering, TA_ARRAY);
    if ((!lowering->program->linked && binding == NULL) || whole.length < 2 || cooked == UINT32_MAX || raw == UINT32_MAX) return 0;
    uint32_t arrays[2] = {
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY, .site = site}),
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY, .site = site})};
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_template_substitution && symbol != TA_GRAMMAR_TOKEN_BACKTICK) continue;
        ta_bytes chunk = {whole.data + text, tinyparse_tree_cursor_start_byte(cursor) - base - text};
        bool invalid;
        uint32_t value = ta_tree_cooked(lowering, chunk, &invalid);
        if (value == 0 && !invalid) return 0;
        uint32_t strings[2] = {invalid ? ta_tree_undefined(ir) : ta_ir_box(ir, value, site),
            ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_TEMPLATE_RAW, .text = chunk}, site)};
        if (strings[1] == 0) return 0;
        for (uint32_t index = 0; index < 2; ++index)
            arrays[index] = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND,
                .type = TA_ARRAY, .site = site, .arguments = {(uint32_t[]){arrays[index], strings[index]}, 2}});
        if (symbol == TA_GRAMMAR_TOKEN_BACKTICK) break;
        text = tinyparse_tree_cursor_end_byte(cursor) - base;
    }
    uint32_t key = ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_WORD, .text = ta_text("value")}, site);
    uint32_t name = ta_tree_tagged_string(lowering, (ta_literal){.kind = TA_WORD, .text = ta_text("raw")}, site);
    if (key == 0 || name == 0) return 0;
    uint32_t descriptor = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_DEFINE, .type = TA_RECORD,
        .site = site, .arguments = {(uint32_t[]){ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_LITERAL,
            .type = TA_RECORD, .site = site}), key, ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = raw,
            .type = TA_ARRAY}), site)}, 3}});
    if (lowering->program->linked) {
        uint32_t table = ta_tree_temporary(lowering, TA_DYNAMIC);
        uint32_t table_val = ta_tree_read(lowering, &frame->node);
        if (table == UINT32_MAX || table_val == 0) return 0;
        if (ir->nodes[table_val].type != TA_DYNAMIC) table_val = ta_ir_box(ir, table_val, site);
        if (table_val == 0) return 0;
        uint32_t slot = lowering->program->template_site_count++;
        uint32_t steps[] = {
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cooked, .variable = TA_ARRAY, .value = arrays[0]}),
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = raw, .variable = TA_ARRAY, .value = arrays[1]}),
            ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_FREEZE, 1, site, (uint32_t[]){
                ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = raw, .type = TA_ARRAY}), site)}}),
            ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, 3, site, (uint32_t[]){
                ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site), name,
                ta_ir_box(ir, descriptor, site)}}),
            ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_FREEZE, 1, site, (uint32_t[]){
                ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site)}}),
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                    ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = table, .type = TA_DYNAMIC}),
                    ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)slot}), site),
                    ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site)}, 3}})}),
        };
        for (size_t index = 0; index < sizeof steps / sizeof steps[0]; ++index)
            if (steps[index] == 0) return 0;
        uint32_t set_table = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = table, .variable = TA_DYNAMIC, .value = table_val});
        uint32_t current = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = table, .type = TA_DYNAMIC}),
                ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)slot}), site)}, 2}});
        uint32_t unmade = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
            .left = current, .right = ta_tree_undefined(ir)});
        uint32_t made = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = unmade,
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {steps, sizeof steps / sizeof steps[0]}})});
        uint32_t result = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = table, .type = TA_DYNAMIC}),
                ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = (double)slot}), site)}, 2}});
        return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site,
            .body = {(uint32_t[]){set_table, made, result}, 3}});
    }
    uint32_t steps[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = cooked, .variable = TA_ARRAY, .value = arrays[0]}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = raw, .variable = TA_ARRAY, .value = arrays[1]}),
        ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_FREEZE, 1, site, (uint32_t[]){
            ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = raw, .type = TA_ARRAY}), site)}}),
        ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, 3, site, (uint32_t[]){
            ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site), name,
            ta_ir_box(ir, descriptor, site)}}),
        ta_tree_native_dropped(lowering, &(ta_tree_native_call){TA_NATIVE_STATIC_OBJECT_FREEZE, 1, site, (uint32_t[]){
            ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site)}}),
        ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = binding->index, .variable = TA_DYNAMIC, .site = site,
            .value = ta_ir_box(ir, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = cooked, .type = TA_ARRAY}), site)}),
    };
    for (size_t index = 0; index < sizeof steps / sizeof steps[0]; ++index)
        if (steps[index] == 0) return 0;
    uint32_t unmade = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = TA_DYNAMIC}),
        .right = ta_tree_undefined(ir)});
    uint32_t made = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site, .condition = unmade,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {steps, sizeof steps / sizeof steps[0]}})});
    return ir->failed ? 0 : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .site = site, .body = {(uint32_t[]){made,
        ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = TA_DYNAMIC})}, 2}});
}

/* A tagged template's values for its call (13.3.11): the template object, then each substitution's
 * value as it is, unconverted. */
static bool ta_tree_tagged_values(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (!ta_tree_push(lowering, ta_tree_template_object(lowering, frame))) return false;
    for (uint32_t index = 0; index < values.count; ++index)
        if (!ta_tree_push(lowering, values.nodes[index])) return false;
    return true;
}

/* A template literal: its substitutions walked, then
 * the text between delimiters and each substitution's string joined in order. A tag's gives its
 * call the template object and the substitutions' values (ta_tree_tagged_values). The text is the
 * source between the opening backtick or a substitution's } and the next ${ or closing backtick,
 * whatever chunks the grammar splits it into. */
static bool ta_tree_template(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_tree_tagged_template(lowering)) return ta_tree_tagged_values(lowering, frame);
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_bytes whole = ta_tree_text(lowering, &frame->node);
    uint32_t base = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    uint32_t site = ta_tree_site(lowering, &frame->node), next = 0, text = 1;
    if (whole.length < 2) return false;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    ta_tree_template_join join = {.site = site};
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_template_substitution && symbol != TA_GRAMMAR_TOKEN_BACKTICK) continue;
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor) - base;
        if (start > text) {
            uint32_t cooked = ta_tree_template_text(lowering, (ta_bytes){whole.data + text, start - text}, &frame->node);
            if (!ta_tree_template_push(lowering, &join, cooked)) return false;
        }
        if (symbol == TA_GRAMMAR_TOKEN_BACKTICK) break;
        if (next == values.count) return false;
        if (!ta_tree_template_push(lowering, &join, values.nodes[next++])) return false;
        text = tinyparse_tree_cursor_end_byte(cursor) - base;
    }
    if (next != values.count) return false;
    uint32_t result;
    if (!join.joined && join.count == 0) {
        result = ta_tree_template_text(lowering, (ta_bytes){whole.data + 1, 0}, &frame->node);
    } else if (!join.joined && join.count == 1) {
        uint32_t only = join.parts[0];
        uint8_t type = lowering->ir.nodes[only].type;
        if (type == TA_STRING) {
            result = only;
        } else {
            if (!ta_tree_operand(type)) return false;
            result = ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_STRING_COERCE, .type = TA_STRING, .site = site,
                .arguments = {(uint32_t[]){type == TA_DYNAMIC ? only : ta_ir_box(&lowering->ir, only, site)}, 1}});
        }
    } else {
        result = ta_tree_string_join_chunk(lowering, &(ta_tree_string_join){
            .parts = join.parts, .count = join.count, .site = site, .text = true});
    }
    return result != 0 && ta_tree_push(lowering, result);
}


/* Whether a member's value is an anonymous function, arrow or class, which takes the key as its
 * name (named evaluation, 13.2.5.5 and 8.4.5). */
static bool ta_tree_anonymous(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *pair)
{
    tinyparse_tree_cursor_storage value = *pair, name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&value);
    /* Through parentheses around one expression (IsFunctionDefinition, 13.2.1.2): ((function () {})),
     * and the nodes the parser keeps around an expression a comment precedes (an assignment with no
     * operator, a sequence of one expression). */
    for (;;) {
        tinyparse_tree_cursor_storage operator = value;
        if (symbol == TA_GRAMMAR_assignment_expression && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) {
            tinyparse_tree_cursor_storage inner = value;
            if (!ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&inner)) return false;
            value = inner;
            symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&value);
            continue;
        }
        if (symbol != TA_GRAMMAR_parenthesized_expression && symbol != TA_GRAMMAR_expression_sequence) break;
        tinyparse_tree_cursor_storage child = value;
        uint32_t count = 0;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return false;
        do {
            ta_grammar_symbol inner = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&child);
            if (inner == TA_GRAMMAR_TOKEN_COMMA) return false;
            if (inner == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || inner == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS || ta_trivia_symbol(inner))
                continue;
            if (count++ == 0) value = child;
        } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
        if (count != 1) return false;
        symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&value);
    }
    if (symbol == TA_GRAMMAR_arrow_function) return true;
    if (symbol != TA_GRAMMAR_function_expression && symbol != TA_GRAMMAR_class_expression && symbol != TA_GRAMMAR_class) return false;
    name = value;
    return !ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name);
}

/* Whether a literal key is __proto__, written as a name or a string, which sets the prototype
 * (B.3.1) when its value is given with a colon. A string is compared by its value, escapes
 * decoded ("\x5f_proto__" is one too); a value longer than nine units fills the buffer and
 * is not. */
static bool ta_tree_proto_key(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key, ta_grammar_symbol symbol)
{
    if (symbol == TA_GRAMMAR_identifier_name) return ta_tree_name_is(lowering, key, ta_text("__proto__"));
    if (symbol != TA_GRAMMAR_string) return false;
    uint8_t units[18];
    ta_buffer value = {units, sizeof units, 0};
    return ta_string_decode(ta_tree_text(lowering, key), &value) &&
        ta_equals_ascii((ta_bytes){units, value.length}, ta_text("__proto__"));
}

/* An object member's own node, past the comments (and the space after them) the grammar puts
 * before it in the member. */
static bool ta_tree_member_node(const ta_tree_lowering *lowering, tinyparse_tree_cursor_storage *member)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)member;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment && symbol != TA_GRAMMAR_Space) return true;
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
}

/* Whether a member before this one of the object literal sets the prototype too: a second
 * __proto__: value is an early error (13.2.5.1), however its key is spelled. */
static bool ta_tree_proto_again(const ta_tree_lowering *lowering, const ta_tree_frame *object, const tinyparse_tree_cursor_storage *member)
{
    tinyparse_tree_cursor_storage child = object->node;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)member);
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) return false;
    do {
        if (tinyparse_tree_cursor_start_byte((tinyparse_tree_cursor *)&child) >= start) return false;
        tinyparse_tree_cursor_storage pair = child, name;
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&child) != TA_GRAMMAR_object_member ||
            !ta_tree_member_node(lowering, &pair) || ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&pair) != TA_GRAMMAR_pair)
            continue;
        name = pair;
        if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_key, &name) &&
            ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&name) &&
            ta_tree_proto_key(lowering, &name, ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name))) return true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
    return false;
}

/* A fixed own data key, including a value that gets its function name from the key. */
static bool ta_tree_data_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *object_member, ta_literal *token)
{
    tinyparse_tree_cursor_storage member = *object_member;
    if (!ta_tree_member_node(lowering, &member)) return false;
    ta_grammar_symbol kind = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&member);
    if (kind == TA_GRAMMAR_identifier) {
        *token = (ta_literal){.kind = TA_WORD, .text = ta_tree_text(lowering, &member)};
        return true;
    }
    tinyparse_tree_cursor_storage key = member;
    if (kind != TA_GRAMMAR_pair || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_key, &key) ||
        !ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&key)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&key);
    if (ta_tree_proto_key(lowering, &key, symbol)) return false;
    if (symbol == TA_GRAMMAR_identifier_name) {
        *token = (ta_literal){.kind = TA_WORD, .text = ta_tree_text(lowering, &key)};
        return true;
    }
    return symbol == TA_GRAMMAR_string && ta_tree_literal(lowering, &key, token);
}

/* Layout construction cannot perform named evaluation. */
static bool ta_tree_layout_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *object_member, ta_literal *token)
{
    tinyparse_tree_cursor_storage member = *object_member;
    return ta_tree_member_node(lowering, &member) && !ta_tree_anonymous(lowering, &member) &&
        ta_tree_data_key(lowering, object_member, token);
}

/* The image's layout of a literal whose keys are all fixed, distinct names or strings, at most
 * TA_LITERAL_FIELDS of them, with no spread, method, accessor, __proto__ or named function value:
 * its index + 1, found or added (program->layouts, by the hash of its names), its field count in
 * *count. Built in one shape_literal call, the literal's shape is the image's, shared by every
 * session. 0 when the literal is built key by key: a linked compilation has no layouts. */
static uint32_t ta_tree_object_layout(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t *count)
{
    ta_program *program = lowering->program;
    if (program->linked) return 0;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t references[TA_LITERAL_FIELDS], hash = 2166136261u, fields = 0;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
    do {
        if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_object_member) continue;
        ta_literal token;
        if (fields == TA_LITERAL_FIELDS || !ta_tree_layout_key(lowering, &child, &token) ||
            !ta_intern_string((ta_emitter){lowering->place, lowering->body},
                (ta_string_request){.literal = token, .decoded_units = &names[fields]}, &references[fields]) ||
            !ta_image_field_name(names[fields])) return 0;
        for (uint32_t other = 0; other < fields; ++other) if (ta_equal(names[fields], names[other])) return 0;
        hash = (hash ^ (uint32_t)names[fields].length) * 16777619u;
        for (size_t unit = 0; unit < names[fields].length; ++unit) hash = (hash ^ names[fields].data[unit]) * 16777619u;
        ++fields;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (fields == 0) return 0;
    const ta_image_layout **bucket = &program->layout_buckets[hash % 64];
    ta_bytes data = {program->data.data, program->data.length};
    for (const ta_image_layout *layout = *bucket; layout; layout = layout->bucket_next) {
        if (layout->hash != hash || layout->count != fields) continue;
        uint32_t field = 0;
        for (; field < fields; ++field) {
            ta_bytes previous;
            if (layout->names[field] != references[field] &&
                (!ta_literal_utf16_at(data, layout->names[field], &previous) || !ta_equal(previous, names[field]))) break;
        }
        if (field == fields) {
            *count = fields;
            return layout->index + 1;
        }
    }
    size_t bytes = fields * sizeof *references;
    ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + bytes, _Alignof(ta_image_layout));
    if (layout == NULL) return 0;
    layout->previous = program->layouts;
    layout->index = layout->previous ? layout->previous->index + 1 : 0;
    layout->hash = hash;
    layout->bucket_next = *bucket;
    layout->count = fields;
    ta_copy(layout->names, references, bytes);
    *bucket = layout;
    program->layouts = layout;
    *count = fields;
    return layout->index + 1;
}

/* An object literal (ECMA-262, 13.2.5). With a layout (ta_tree_object_layout, its index + 1 in
 * state[1]), each member's value is pushed in order and the leave makes the object in one
 * shape_literal call. Else a new ordinary object, then each member defined on it in order
 * (13.2.5.5): the object is kept in the frame (state[2]) and each member's case replaces it. */
static bool ta_tree_object_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t count = 0;
    frame->state[1] = ta_tree_object_layout(lowering, frame, &count);
    frame->state[0] = count;
    if (frame->state[1] != 0) return true;
    frame->state[2] = ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_LITERAL,
        .type = TA_RECORD, .site = ta_tree_site(lowering, &frame->node), .arguments = {NULL, 0}});
    return frame->state[2] != 0;
}

/* The literal's object; with a layout, the shape_literal call (TA_ALL_INTRINSICS + fields - 1, the
 * import emit.c writes as shape_literal) of the layout's ordinal and the values in order. */
static bool ta_tree_object_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (frame->state[1] == 0) return ta_tree_push(lowering, frame->state[2]);
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != frame->state[0] || values.count == 0 || values.count > TA_LITERAL_FIELDS) return false;
    const ta_ir_result_shape *shape = lowering->body->function->result_shape;
    if (shape != NULL && lowering->frame_count >= 2 &&
        (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).symbol == TA_GRAMMAR_return_statement) {
        if (values.count != shape->count) return false;
        for (uint32_t index = 0; index < values.count; ++index) lowering->result_fields[index] = values.nodes[index];
        lowering->result_field_count = values.count;
        lowering->result_literal = true;
        return ta_tree_push(lowering, values.nodes[0]);
    }
    uint32_t arguments[TA_LITERAL_FIELDS + 1];
    arguments[0] = ta_tree_word(ir, (int32_t)(frame->state[1] - 1));
    for (uint32_t index = 0; index < values.count; ++index) arguments[1 + index] = values.nodes[index];
    return ta_tree_push(lowering, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_ALL_INTRINSICS + values.count - 1, .type = TA_RECORD, .site = ta_tree_site(lowering, &frame->node),
        .arguments = {arguments, values.count + 1}}));
}

/* A method's key (13.2.5.4): a name, a keyword used as one, a string's or a number's value, or a
 * computed name's value made a property key (property_name). 0 refuses. */
static uint32_t ta_tree_method_key(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *key)
{
    ta_ir *ir = &lowering->ir;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)key);
    tinyparse_tree_cursor_storage child = *key;
    if (symbol != TA_GRAMMAR_string && symbol != TA_GRAMMAR_number && symbol != TA_GRAMMAR_computed_property_name)
        return ta_tree_name_string(lowering, key);
    if (symbol == TA_GRAMMAR_computed_property_name && !ta_tree_child(lowering, TA_GRAMMAR_FIELD_expression, &child)) return 0;
    uint32_t height = lowering->value_count;
    if (!ta_tree_lower(lowering, &child) || lowering->value_count != height + 1) return 0;
    uint32_t value = lowering->values[--lowering->value_count], site = ta_tree_site(lowering, key);
    uint8_t type = ir->nodes[value].type;
    if (!ta_tree_operand(type) || (value = ta_ir_box(ir, value, site)) == 0) return 0;
    if (symbol != TA_GRAMMAR_computed_property_name || type == TA_STRING || type == TA_NUMBER) return value;
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_NAME, .type = TA_DYNAMIC,
        .site = site, .arguments = {(uint32_t[]){value}, 1}});
}

/* A method, a getter or a setter of an object literal (15.4.4, 15.4.5): its closure
 * (ta_tree_member_closure, the nested function the scan made for it) defined under its key by
 * class_method with TA_METHOD_LITERAL: enumerable, named by its key, the object its home. */
static bool ta_tree_object_method(ta_tree_lowering *lowering, ta_tree_frame *object, const tinyparse_tree_cursor_storage *method)
{
    ta_ir *ir = &lowering->ir;
    tinyparse_tree_cursor_storage parameters = *method, part = *method, key = {0};
    bool keyed = false;
    uint32_t flags = TA_METHOD_LITERAL;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_parameters, &parameters) ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) return false;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&part) != TA_GRAMMAR_method_head) continue;
        tinyparse_tree_cursor_storage head = part;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&head)) return false;
        do {
            ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head);
            if (symbol == TA_GRAMMAR_kw_get) flags |= TA_METHOD_GET;
            else if (symbol == TA_GRAMMAR_kw_set) flags |= TA_METHOD_SET;
            else if (symbol == TA_GRAMMAR_property_key) {
                key = head;
                keyed = true;
            }
        } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&head));
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&part));
    if (!keyed || !ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&key)) return false;
    /* A private name keys a class's element only (15.4.1, PrivateBoundIdentifiers of an object literal). */
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&key) == TA_GRAMMAR_private_property_identifier)
        return ta_tree_early_error(lowering, &key, "A private name keys only a class's element"), false;
    /* A getter takes no parameters and a setter exactly one, not a rest (15.4.1). */
    if (flags & (TA_METHOD_GET | TA_METHOD_SET)) {
        uint32_t count = 0;
        bool rest = false;
        tinyparse_tree_cursor_storage child = parameters;
        if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&child)) do {
            if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&child) != TA_GRAMMAR_formal_parameter ||
                ta_tree_this_parameter(lowering, &child)) continue;
            ta_bytes text = ta_tree_text(lowering, &child);
            rest = rest || (text.length >= 3 && ta_equal((ta_bytes){text.data, 3}, ta_text("...")));
            ++count;
        } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&child));
        if ((flags & TA_METHOD_GET) && count != 0)
            return ta_tree_early_error(lowering, &parameters, "A getter takes no parameters"), false;
        if ((flags & TA_METHOD_SET) && (count != 1 || rest))
            return ta_tree_early_error(lowering, &parameters, "A setter takes exactly one parameter"), false;
    }
    uint32_t site = ta_tree_site(lowering, method), name = ta_tree_method_key(lowering, &key);
    uint32_t id = ta_closure_made_at(lowering->program, &(ta_closure_site){lowering->place->source_index,
        ta_tree_token_start(lowering->syntax, &parameters), lowering->body->owner});
    if (name == 0 || id == 0) return false;
    uint32_t closure = ta_tree_member_closure(lowering, &(ta_tree_member_site){method, id});
    if (closure == 0) return false;
    object->state[2] = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLASS_METHOD,
        .type = TA_RECORD, .site = site, .arguments = {(uint32_t[]){object->state[2], ta_ir_box(ir, name, site), closure,
        ta_tree_word(ir, (int32_t)flags)}, 4}});
    return object->state[2] != 0;
}

/* A member that is a method is defined on entering, its subtree the nested function's. */
static bool ta_tree_object_member_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage member = frame->node, initializer = frame->node;
    frame->state[0] = 0;
    /* { a = 1 } is CoverInitializedName: the grammar reads it for a destructuring pattern, and in an
     * object literal it is always an early error (13.2.5.1). */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_shorthand, &member) &&
        ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &initializer))
        return ta_tree_early_error(lowering, &frame->node, "an initializer in an object literal ({ a = 1 }) is only for a destructuring pattern");
    member = frame->node;
    if (!ta_tree_member_node(lowering, &member) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&member) != TA_GRAMMAR_method_definition) return true;
    ta_tree_frame *object = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    frame->state[0] = 1;
    frame->visit = TA_TREE_NONE;
    return object->symbol == TA_GRAMMAR_object && ta_tree_object_method(lowering, &(*ta_tree_frame_at(lowering, lowering->frame_count - 2)), &member);
}

/* One member of an object literal, defined on the object its literal's frame keeps. */
static bool ta_tree_object_member(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_frame *object = &(*ta_tree_frame_at(lowering, lowering->frame_count - 2));
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (frame->state[0] == 1) return values.count == 0; /* A method, defined on entering. */
    uint32_t site = ta_tree_site(lowering, &frame->node), key = 0, value;
    tinyparse_tree_cursor_storage member = frame->node;
    if (object->symbol != TA_GRAMMAR_object || values.count == 0 ||
        !ta_tree_member_node(lowering, &member)) return false;
    ta_grammar_symbol kind = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&member);
    uint16_t intrinsic = TA_INTRINSIC_OBJECT_DEFINE;
    value = values.nodes[values.count - 1];
    if (!ta_tree_operand(ir->nodes[value].type)) return false;
    /* A layout retains its field values until representation. A private record may never
     * need their tagged forms. */
    if (object->state[1] != 0) return values.count <= 2 && kind != TA_GRAMMAR_spread_element && ta_tree_push(lowering, value);
    if ((value = ta_ir_box(ir, value, site)) == 0) return false;
    if (kind == TA_GRAMMAR_spread_element) {
        /* ...value copies its own enumerable properties (CopyDataProperties, 13.2.5.5). */
        object->state[2] = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_SPREAD,
            .type = TA_RECORD, .site = site, .arguments = {(uint32_t[]){object->state[2], value}, 2}});
        return values.count == 1 && object->state[2] != 0;
    }
    if (kind == TA_GRAMMAR_identifier) {
        if (values.count != 1) return false;
        key = ta_tree_name_string(lowering, &member);
    } else if (kind == TA_GRAMMAR_pair) {
        tinyparse_tree_cursor_storage name = member;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_key, &name) ||
            !ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&name)) return false;
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&name);
        if (ta_tree_anonymous(lowering, &member)) intrinsic = TA_INTRINSIC_OBJECT_DEFINE_NAMED;
        if (ta_tree_proto_key(lowering, &name, symbol)) {
            if (ta_tree_proto_again(lowering, object, &frame->node))
                return ta_tree_early_error(lowering, &member, "a duplicate __proto__ in an object literal");
            intrinsic = TA_INTRINSIC_OBJECT_LITERAL_PROTO;
        }
        if (symbol == TA_GRAMMAR_identifier_name) {
            if (values.count != 1) return false;
            key = ta_tree_name_string(lowering, &name);
        } else {
            /* A string's or a number's value, or a computed name's (ToPropertyKey, 13.2.5.4). */
            if (values.count != 2) return false;
            key = values.nodes[0];
            if (!ta_tree_operand(ir->nodes[key].type)) return false;
            uint8_t type = ir->nodes[key].type;
            key = ta_ir_box(ir, key, site);
            if (symbol == TA_GRAMMAR_computed_property_name && type != TA_STRING && type != TA_NUMBER)
                key = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_NAME,
                    .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){key}, 1}});
        }
    } else return false;
    if (key == 0) return false;
    if (ir->nodes[key].type != TA_DYNAMIC) key = ta_ir_box(ir, key, site);
    object->state[2] = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = intrinsic,
        .type = TA_RECORD, .site = site, .arguments = {(uint32_t[]){object->state[2], key, value}, 3}});
    return object->state[2] != 0;
}

/* A spread element: its value, which the array or object literal around it spreads, or, in
 * arguments, the call that builds its argument list (ta_tree_spread_dispatch). */
static bool ta_tree_spread_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    if (lowering->frame_count < 2) return false;
    uint16_t parent = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).symbol;
    if (parent == TA_GRAMMAR_array_element || parent == TA_GRAMMAR_object_member) return true;
    /* An argument: only of a call that builds its argument list (ta_tree_spread_dispatch): a
     * construction other than a collection's, a call of a value or of a top-level function; a
     * library call, a Math method's and a collection method's take their arguments one by one. */
    if (parent != TA_GRAMMAR_arguments || lowering->frame_count < 3) return false;
    const ta_tree_frame *owner = &(*ta_tree_frame_at(lowering, lowering->frame_count - 3));
    if (owner->symbol == TA_GRAMMAR_new_expression) return owner->state[0] == 0;
    if (owner->symbol != TA_GRAMMAR_call_tail || lowering->frame_count < 4) return false;
    const ta_tree_frame *chain = &(*ta_tree_frame_at(lowering, lowering->frame_count - 4));
    return chain->symbol == TA_GRAMMAR_member_or_call &&
        (chain->state[1] == TA_TREE_CHAIN_VALUE || chain->state[1] == TA_TREE_CHAIN_DIRECT);
}

/* An array literal (ECMA-262, 13.2.4): a new array, then each element appended in order, boxed, and
 * each elision a hole (a comma after [ or after another comma). A spread element (13.2.4.1) keeps
 * the array in a local and appends what its value's iterator gives (ta_tree_spread). */
static bool ta_tree_array(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t site = ta_tree_site(lowering, &frame->node), next = 0, kept = UINT32_MAX;
    uint32_t array = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_NEW, .type = TA_ARRAY,
        .site = site, .arguments = {NULL, 0}});
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    bool element = false; /* Whether the last element or delimiter was an element. */
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_array_element) {
            tinyparse_tree_cursor_storage inner = child;
            bool spread = tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner) &&
                ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_spread_element;
            if (next == values.count) return false;
            uint32_t value = values.nodes[next++];
            uint8_t type = ir->nodes[value].type;
            if (spread) {
                if (kept == UINT32_MAX && (kept = ta_tree_temporary(lowering, TA_ARRAY)) == UINT32_MAX) return false;
                uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept, .variable = TA_ARRAY, .value = array});
                uint32_t appended = ta_tree_spread(lowering, &(ta_tree_spread_request){kept, value, site});
                if (appended == 0) return false;
                array = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_ARRAY, .body = {(uint32_t[]){set, appended,
                    ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_ARRAY})}, 3}});
                element = true;
                continue;
            }
            if (!ta_tree_operand(type)) return false;
            array = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_APPEND, .type = TA_ARRAY,
                .site = site, .arguments = {(uint32_t[]){array, type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site)}, 2}});
            element = true;
        } else if (symbol == TA_GRAMMAR_TOKEN_COMMA) {
            if (!element)
                array = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_HOLE, .type = TA_ARRAY,
                    .site = site, .arguments = {(uint32_t[]){array}, 1}});
            element = false;
        }
    }
    return next == values.count && ta_tree_push(lowering, array);
}

/* A substitution's one value: its expression's (the comma operator's node when there are several). */
static bool ta_tree_substitution(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    return values.count == 1 && ta_tree_push(lowering, values.nodes[0]);
}

/* The undefined keyword: the tagged undefined. */
/* undefined: the constant, or a binding named undefined where one is in scope (resolve.c). */
static bool ta_tree_undefined_keyword(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_tree_bound_undefined(lowering, &frame->node))
        return ta_tree_identifier(lowering, frame);
    return ta_tree_push(lowering, ta_tree_undefined(&lowering->ir));
}

/* Arguments: a comma after ( or after another comma is an empty argument, an early error (13.3:
 * only the last argument may be followed by a comma); the grammar takes f(1,,2). */
static bool ta_tree_arguments_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    ta_grammar_symbol last = TA_GRAMMAR_SYMBOL_COUNT;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment || symbol == TA_GRAMMAR_block_comment) continue;
        if (symbol == TA_GRAMMAR_TOKEN_COMMA && (last == TA_GRAMMAR_TOKEN_COMMA || last == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS))
            return ta_tree_early_error(lowering, &child, "an empty argument");
        last = symbol;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return true;
}

static bool ta_tree_jsx_unsupported(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return ta_tree_unsupported(lowering, &frame->node, "JSX syntax is not supported");
}

static const ta_tree_case ta_tree_expression_rows[] = {
    {TA_GRAMMAR_new_expression, TA_TREE_WALKED, ta_tree_new_enter, ta_tree_new_leave},
    {TA_GRAMMAR_kw_new, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_number, TA_TREE_OPAQUE, NULL, ta_tree_number},
    {TA_GRAMMAR_regex, TA_TREE_OPAQUE, NULL, ta_tree_regex},
    {TA_GRAMMAR_string, TA_TREE_OPAQUE, NULL, ta_tree_string},
    {TA_GRAMMAR_identifier, TA_TREE_WALKED, NULL, ta_tree_identifier},
    {TA_GRAMMAR_parenthesized_expression, TA_TREE_WALKED, ta_tree_parenthesized_enter, NULL},
    {TA_GRAMMAR_additive_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_multiplicative_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_exponent_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_shift_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_relational_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_equality_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_and_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_xor_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_bitwise_or_expression, TA_TREE_WALKED, NULL, ta_tree_binary},
    {TA_GRAMMAR_kw_null, TA_TREE_OPAQUE, NULL, ta_tree_keyword},
    {TA_GRAMMAR_kw_true, TA_TREE_OPAQUE, NULL, ta_tree_keyword},
    {TA_GRAMMAR_kw_false, TA_TREE_OPAQUE, NULL, ta_tree_keyword},
    {TA_GRAMMAR_prefixed_unary_expression, TA_TREE_WALKED, ta_tree_unary_enter, ta_tree_unary_leave},
    {TA_GRAMMAR_logical_and_expression, TA_TREE_WALKED, NULL, ta_tree_logical_chain},
    {TA_GRAMMAR_logical_or_expression, TA_TREE_WALKED, NULL, ta_tree_logical_chain},
    {TA_GRAMMAR_nullish_expression, TA_TREE_WALKED, NULL, ta_tree_logical_chain},
    {TA_GRAMMAR_ternary_expression, TA_TREE_WALKED, NULL, ta_tree_conditional},
    {TA_GRAMMAR_expression_sequence, TA_TREE_WALKED, NULL, ta_tree_comma},
    {TA_GRAMMAR_assignment_expression, TA_TREE_WALKED, ta_tree_assignment_enter, ta_tree_assignment_leave},
    {TA_GRAMMAR_update_expression, TA_TREE_WALKED, ta_tree_update, NULL},
    {TA_GRAMMAR_assertion_suffix, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_non_null_bang, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_type_arguments, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_type_arguments_instantiation, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_type_assertion, TA_TREE_WALKED, ta_tree_type_assertion, NULL},
    {TA_GRAMMAR_type_parameters, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_member_or_call, TA_TREE_WALKED, ta_tree_chain_enter, ta_tree_chain_leave},
    {TA_GRAMMAR_call_tail, TA_TREE_WALKED, ta_tree_tail_enter, ta_tree_tail_leave},
    {TA_GRAMMAR_TOKEN_DOT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_QUESTION_DOT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LEFT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_RIGHT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_identifier_name, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_arguments, TA_TREE_WALKED, ta_tree_arguments_enter, NULL},
    /* The operators: their nodes' cases read them. */
    {TA_GRAMMAR_TOKEN_PLUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_ASTERISK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_Div, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PERCENT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_LESS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_CARET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PLUS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_ASTERISK_ASTERISK_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_SLASH_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PERCENT_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LESS_LESS_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_GREATER_GREATER_GREATER_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_CARET_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_unary_minus, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_unary_plus, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_EXCLAMATION, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_TILDE, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_typeof, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_await, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_void, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_delete, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR_BAR, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_QUESTION_QUESTION, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_QUESTION, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_COLON, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BAR_BAR_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_QUESTION_QUESTION_EQUALS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_PLUS_PLUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_MINUS_MINUS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_undefined, TA_TREE_OPAQUE, NULL, ta_tree_undefined_keyword},
    {TA_GRAMMAR_template_string, TA_TREE_WALKED, NULL, ta_tree_template},
    {TA_GRAMMAR_template_substitution, TA_TREE_WALKED, NULL, ta_tree_substitution},
    {TA_GRAMMAR_template_chars, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_backtick, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_dollar, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_TOKEN_BACKTICK, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_DOLLAR_LEFT_BRACE, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_array, TA_TREE_WALKED, NULL, ta_tree_array},
    {TA_GRAMMAR_array_element, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_spread_element, TA_TREE_WALKED, ta_tree_spread_enter, NULL},
    {TA_GRAMMAR_object, TA_TREE_WALKED, ta_tree_object_enter, ta_tree_object_leave},
    {TA_GRAMMAR_object_member, TA_TREE_WALKED, ta_tree_object_member_enter, ta_tree_object_member},
    {TA_GRAMMAR_pair, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_jsx_element, TA_TREE_OPAQUE, ta_tree_jsx_unsupported, NULL},
    {TA_GRAMMAR_jsx_paired_element, TA_TREE_OPAQUE, ta_tree_jsx_unsupported, NULL},
    {TA_GRAMMAR_jsx_self_closing_element, TA_TREE_OPAQUE, ta_tree_jsx_unsupported, NULL},
};
const ta_tree_cases ta_tree_expression_cases = {ta_tree_expression_rows,
                                                sizeof ta_tree_expression_rows / sizeof ta_tree_expression_rows[0]};
