/* The expressions the lowering from the tree covers (lower-tree.h): literals, names, the binary
 * operators, assignment and update of the function's locals, and direct calls of top-level functions.
 * What a case does not know how to lower it refuses, and the function is a compile error. */
#include "lower-tree.h"
#include "number.h"

/* A member_or_call frame's state[1]: a direct call of a top-level function, a chain of a value, or
 * a call of one of the library's names (lower-tree-library.c), or a call of a Math method or of Number. */
enum { TA_TREE_CHAIN_DIRECT = 1, TA_TREE_CHAIN_VALUE = 2, TA_TREE_CHAIN_LIBRARY = 3,
    TA_TREE_CHAIN_MATH = 4 };

/* Whether the frame below the walk's top is a chain whose first call is settled on entering. */
static bool ta_tree_settled_call(const ta_tree_lowering *lowering)
{
    if (lowering->frame_count < 2) return false;
    const ta_tree_frame *chain = &lowering->frames[lowering->frame_count - 2];
    return chain->symbol == TA_GRAMMAR_member_or_call &&
        (chain->state[1] == TA_TREE_CHAIN_DIRECT || chain->state[1] == TA_TREE_CHAIN_LIBRARY);
}

/* Whether the frame below the walk's top is a chain of a Math method or of Number. */
static bool ta_tree_math_chain(const ta_tree_lowering *lowering)
{
    return lowering->frame_count >= 2 && lowering->frames[lowering->frame_count - 2].symbol == TA_GRAMMAR_member_or_call &&
        lowering->frames[lowering->frame_count - 2].state[1] == TA_TREE_CHAIN_MATH;
}

/* A literal's token: the scanner's, at the node's first byte. */
static bool ta_tree_literal(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_token *token)
{
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (site == 0) return false;
    *token = lowering->reader->source->tokens[site - 1];
    return token->offset == tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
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
    uint32_t offset = (uint32_t)data->length;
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
    ta_token token;
    double value;
    if (!ta_tree_literal(lowering, frame, &token) || token.kind != TA_LITERAL_NUMBER) return false;
    if (ta_bigint_token(token)) return ta_tree_bigint(lowering, token.text);
    if (!ta_parse_number(token.text, TA_NUMBER_SOURCE, &value)) return false;
    return ta_tree_push(lowering, ta_ir_f64_const(&lowering->ir, (ta_ir_f64_const_fields){.f64 = value}));
}

static bool ta_tree_string(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_token token;
    uint32_t offset;
    if (!ta_tree_literal(lowering, frame, &token) || token.kind != TA_LITERAL_STRING ||
        !ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = token}, &offset)) return false;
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

/* The types an operation takes, boxed where they are not its own; the rest (BigInt, handles that
 * convert by kind) are not lowered yet. */
static bool ta_tree_scalar(uint8_t type)
{
    return type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC || type == TA_NULL;
}

static uint32_t ta_tree_negated(ta_ir *ir, uint32_t test, bool negate)
{
    return negate ? ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = test}) : test;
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
    bool numbers = lt == TA_NUMBER && rt == TA_NUMBER, dynamic = lt == TA_DYNAMIC || rt == TA_DYNAMIC;
    if (ta_bitwise_operator(opcode)) {
        if (numbers) {
            uint32_t word = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){left}, 1}}),
                .right = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){right}, 1}})});
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = opcode == TA_OP_I32_SHR_U ? TA_OP_F64_CONVERT_I32_U : TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
        }
        uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
        return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    }
    switch (opcode) {
    case TA_OP_F64_ADD:
        if (numbers) break;
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CONCAT, .type = TA_STRING,
                .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
        {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ADD,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right}, 2}});
            if (lt == TA_STRING || rt == TA_STRING) return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_WRAP_I64, .type = TA_STRING, .operand = value});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV: case TA_NUMERIC_REMAINDER: case TA_NUMERIC_POWER:
        if (numbers) {
            if (opcode == TA_NUMERIC_REMAINDER || opcode == TA_NUMERIC_POWER)
                return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = opcode == TA_NUMERIC_POWER ?
                    TA_INTRINSIC_NUMBER_POWER : TA_INTRINSIC_NUMBER_REMAINDER, .type = TA_NUMBER, .site = site,
                    .arguments = {(uint32_t[]){left, right}, 2}});
            break;
        } else {
            uint32_t value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_ARITHMETIC,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
            return dynamic ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
        }
    case TA_OP_F64_LT: case TA_OP_F64_GT: case TA_OP_F64_LE: case TA_OP_F64_GE:
        if (numbers) break;
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_RELATIONAL, .type = TA_BOOLEAN,
            .site = site, .arguments = {(uint32_t[]){left, right, ta_tree_word(ir, opcode)}, 3}});
    case TA_ABSTRACT_EQ: case TA_ABSTRACT_NE:
        if (lt != rt || lt == TA_DYNAMIC)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_LOOSE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), opcode == TA_ABSTRACT_NE);
        opcode = opcode == TA_ABSTRACT_EQ ? TA_OP_F64_EQ : TA_OP_F64_NE;
        /* fall through: equal known types compare as strict equality does. */
    case TA_OP_F64_EQ: case TA_OP_F64_NE: {
        bool negate = opcode == TA_OP_F64_NE;
        if (numbers) break;
        if ((lt == TA_DYNAMIC && rt == TA_NUMBER) || (lt == TA_NUMBER && rt == TA_DYNAMIC)) {
            /* Non-number tags are NaN encodings: numeric equality is strict equality here. */
            if (lt == TA_DYNAMIC) left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = left});
            else right = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = right});
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = TA_BOOLEAN, .left = left, .right = right});
        }
        if (dynamic) {
            uint8_t known = lt == TA_DYNAMIC ? rt : lt;
            if (known == TA_VOID || known == TA_NULL || known == TA_BOOLEAN)
                return ta_tree_negated(ir, ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN,
                    .left = ta_ir_box(ir, left, 0), .right = ta_ir_box(ir, right, 0)}), negate);
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        }
        if (lt == TA_STRING && rt == TA_STRING)
            return ta_tree_negated(ir, ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_EQUAL,
                .type = TA_BOOLEAN, .site = site, .arguments = {(uint32_t[]){left, right}, 2}}), negate);
        if (lt == rt && lt == TA_BOOLEAN)
            return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = negate ? TA_OP_I32_NE : TA_OP_I32_EQ, .type = TA_BOOLEAN,
                .left = left, .right = right});
        /* Two different known types, or two singletons: the answer is known; both still run. */
        uint32_t answer = ta_tree_word(ir, (lt == rt) != negate);
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_BOOLEAN, .body = {(uint32_t[]){
            ta_ir_drop(ir, (ta_ir_drop_fields){.value = left}), ta_ir_drop(ir, (ta_ir_drop_fields){.value = right}), answer}, 3}});
    }
    default:
        return 0;
    }
    bool comparison = opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE;
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = comparison ? TA_BOOLEAN : TA_NUMBER, .left = left, .right = right});
}

/* A module's binding read: its global, after the check that it is initialized when it has one. */
static uint32_t ta_tree_module_read(ta_ir *ir, const ta_module_binding *binding, uint32_t site)
{
    uint32_t read = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->index, .type = binding->type});
    if (!binding->flag) return read;
    uint32_t flag = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = binding->flag - 1, .type = TA_BOOLEAN});
    uint32_t check = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_MODULE_INITIALIZED,
        .type = TA_VOID, .site = site, .arguments = {(uint32_t[]){flag}, 1}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = binding->type, .body = {(uint32_t[]){check, read}, 2}});
}

/* A global the source does not declare: a built-in the realm starts with, the script environment,
 * or the global object's property, a ReferenceError when it has none. A planned global is not lowered yet. */
static uint32_t ta_tree_global_read(ta_tree_lowering *lowering, ta_bytes name, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    /* A session variable (a chart's datamodel), before the global environment. */
    ta_tree_name session = ta_tree_session_name(lowering, name);
    if (session.kind == TA_TREE_NAME_SESSION) return ta_tree_session_read(lowering, &session);
    for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_native_methods[ta_initial_globals[i]].name)))
            return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
                .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_tree_word(ir, (int32_t)ta_initial_globals[i])}, 1}});
    for (size_t i = 0; i < sizeof ta_planned_globals / sizeof ta_planned_globals[0]; ++i)
        if (ta_equal(name, ta_text(ta_planned_globals[i]))) return 0;
    uint32_t key;
    if (!ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = (ta_token){.kind = TA_WORD, .text = name}}, &key)) return 0;
    if (lowering->program->script_entries || ta_equal(name, ta_text("Number")) || ta_equal(name, ta_text("BigInt")) ||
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
    if (!ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = (ta_token){.kind = TA_WORD,
        .text = {text, name.length + sizeof suffix - 1}}}, &message)) return 0;
    lowering->program->exception_tag = true;
    uint32_t object = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
        .type = TA_RECORD, .site = site});
    uint32_t has = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_HAS, .type = TA_BOOLEAN,
        .site = site, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
        object}, 2}});
    uint32_t missing = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .site = site,
        .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = has}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_throw_error(ir,
            (ta_ir_throw_error_parameters){.kind = TA_ERROR_REFERENCEERROR, .message = (int32_t)message, .site = site})}, 1}})});
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_OBJECT_READ_FIELD,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GLOBAL_OBJECT, .type = TA_RECORD, .site = site}), ta_tree_word(ir, (int32_t)key)}, 2}});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){missing, read}, 2}});
}

/* What the identifier at node reads: a local, a module's binding or a global; 0 for what the token
 * compiler reads (a function as a value, a captured binding, a name in its temporal dead zone). */
static uint32_t ta_tree_read(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_name name = ta_tree_resolve(lowering, node);
    if (name.kind == TA_TREE_NAME_LOCAL || name.kind == TA_TREE_NAME_CELL) return ta_tree_name_read(lowering, &name);
    if (name.kind == TA_TREE_NAME_FUNCTION) return ta_tree_function_value(lowering, node);
    if (name.kind != TA_TREE_NAME_NONE) return 0;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    if (reference == TA_RESOLVE_NONE) return 0;
    uint32_t site = ta_tree_site(lowering, node);
    ta_bytes text = ta_tree_text(lowering, node);
    uint32_t binding = resolved->references[reference].binding;
    if (binding != TA_RESOLVE_NONE) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) return 0;
        /* A script's top-level binding is the realm's, read by its name (lower-tree-module.c). */
        ta_tree_name module_name = ta_tree_module_name(lowering, node);
        if (module_name.kind == TA_TREE_NAME_MODULE && !ta_module_name(lowering->program, lowering->reader->source_index, entry->name))
            return ta_tree_name_read(lowering, &module_name);
        if (entry->kind == TA_BIND_FUNCTION) return 0;
        const ta_module_binding *module = ta_module_name(lowering->program, lowering->reader->source_index, entry->name);
        return module ? ta_tree_module_read(ir, module, site) : 0;
    }
    /* An escaped identifier is not lowered yet: the text is not the name. */
    for (size_t i = 0; i < text.length; ++i) if (text.data[i] == '\\') return 0;
    if (ta_equal(text, ta_text("undefined")))
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (ta_equal(text, ta_text("NaN"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = ta_binary64_nan()});
    if (ta_equal(text, ta_text("Infinity"))) return ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0 / 0.0});
    if (ta_callable(lowering->program, lowering->reader->source_index, text) != UINT32_MAX ||
        ta_module_name(lowering->program, lowering->reader->source_index, text)) return 0;
    return ta_tree_global_read(lowering, text, site);
}

/* A name read. The callee of a call is its call's (ta_tree_call). */
static bool ta_tree_identifier(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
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

/* A binary operator's node: its operands left to right, folded at each operator child in order (the
 * grammar keeps a chain of one precedence flat: a + b - c is one node). */
static bool ta_tree_binary(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 2) return false;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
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
        size_t row = 0, rows = sizeof ta_binary_operators / sizeof ta_binary_operators[0];
        while (row < rows && ta_binary_operators[row].symbol != symbol) ++row;
        if (row == rows || next == values.count) return false;
        ta_tree_operation_input input = {ta_binary_operators[row].opcode, result, values.nodes[next++], ta_tree_site(lowering, &child)};
        if (input.opcode == TA_IN_ARRAY) result = ta_tree_in(&lowering->ir, &input);
        else result = ta_tree_operation(lowering, &input);
        if (result == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return next == values.count && ta_tree_push(lowering, result);
}

/* A local an assignment or an update writes: the name at node, a writable binding of the function
 * held in a frame local (a const, a name in its temporal dead zone, a cell or a global is refused). */
static bool ta_tree_writable(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_tree_name *name)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier) return false;
    *name = ta_tree_resolve(lowering, node);
    if (name->kind == TA_TREE_NAME_NONE) *name = ta_tree_module_name(lowering, node);
    if (name->kind == TA_TREE_NAME_NONE) {
        *name = ta_tree_session_name(lowering, ta_tree_text(lowering, node));
        if (name->kind == TA_TREE_NAME_SESSION) return true;
    }
    if (name->kind != TA_TREE_NAME_LOCAL && name->kind != TA_TREE_NAME_CELL && name->kind != TA_TREE_NAME_MODULE) return false;
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node));
    if (reference == TA_RESOLVE_NONE || resolved->references[reference].binding == TA_RESOLVE_NONE) return false;
    uint32_t binding = resolved->references[reference].binding;
    uint8_t kind = resolved->bindings[binding].kind;
    /* A script's const is the realm's, whose write throws the TypeError itself. */
    if (kind == TA_BIND_CONST && ta_tree_script_binding(lowering, binding)) return true;
    return kind != TA_BIND_CONST && kind != TA_BIND_IMPORT && kind != TA_BIND_SELF;
}

/* Whether the value of the node being left is dropped: an expression statement's whole expression. */
static bool ta_tree_discarded(const ta_tree_lowering *lowering)
{
    return lowering->frame_count > 1 && lowering->frames[lowering->frame_count - 2].symbol == TA_GRAMMAR_expression_statement;
}

/* A write of value to the local: its value kept, or dropped when the expression's is. A value of
 * another type than the local's is refused unless the local is dynamic (the pass boxes it). */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type);

static bool ta_tree_write(ta_tree_lowering *lowering, const ta_tree_name *name, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    if (value == 0) return false;
    uint8_t type = ir->nodes[value].type;
    /* A captured binding is written through its cell (tagged), and the expression's value kept in a
     * temporary of its own type. */
    if (name->kind == TA_TREE_NAME_CELL || name->kind == TA_TREE_NAME_MODULE || name->kind == TA_TREE_NAME_SESSION) {
        if (!ta_tree_operand(type)) return false;
        if (ta_tree_discarded(lowering)) return ta_tree_push(lowering, ta_tree_name_write(lowering, name, value));
        uint32_t kept = ta_tree_temporary(lowering, type);
        if (kept == UINT32_MAX) return false;
        uint32_t write = ta_tree_name_write(lowering, name, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept,
            .variable = type, .value = value}));
        return write != 0 && ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = type,
            .body = {(uint32_t[]){write, ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = type})}, 2}}));
    }
    /* A value the local cannot hold: lowered again with the local dynamic. */
    if (type != name->type && !(name->type == TA_DYNAMIC && ta_tree_scalar(type))) return ta_tree_widen_name(lowering, name);
    if (ta_tree_discarded(lowering))
        return ta_tree_push(lowering, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = name->index, .variable = name->type, .value = value}));
    return ta_tree_push(lowering, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = name->index, .variable = name->type, .value = value}));
}

/* A frame local of the function no binding names: a temporary of the lowering. */
static uint32_t ta_tree_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return UINT32_MAX;
    function->local_types[function->local_count] = type;
    return function->parameter_count + function->local_count++;
}

/* A constant of the null, true and false keywords: null is the word 0 of its own type. */
static bool ta_tree_keyword(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    int32_t value = frame->symbol == TA_GRAMMAR_kw_true;
    uint8_t type = frame->symbol == TA_GRAMMAR_kw_null ? TA_NULL : TA_BOOLEAN;
    return ta_tree_push(lowering, ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = value, .type = type}));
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

/* Whether a tagged value is undefined or null: first, its first read (a local.tee or local.get of
 * the local kept names), compared with undefined, then the kept local with null. */
static uint32_t ta_tree_nullish(ta_ir *ir, uint32_t first, const ta_tree_kept *kept)
{
    if (first == 0) return 0;
    uint32_t is_void = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN, .left = first,
        .right = ta_tree_undefined(ir)});
    uint32_t is_null = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = ta_tree_kept_value(ir, kept),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NULL), .type = TA_DYNAMIC})});
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_OR, .type = TA_BOOLEAN, .left = is_void, .right = is_null});
}

/* Two arms' common type: their own when they agree, else the tagged value both box to. */
static uint8_t ta_tree_join(const ta_ir *ir, uint32_t first, uint32_t second)
{
    uint8_t one = ir->nodes[first].type, other = ir->nodes[second].type;
    if (one == other) return one;
    return ta_tree_scalar(one) && ta_tree_scalar(other) ? TA_DYNAMIC : 0;
}

/* The arms of a value's if: the one value each, joined to type. */
typedef struct {
    uint32_t condition, consequent, alternative, site;
} ta_tree_choice;

static uint32_t ta_tree_choose(ta_ir *ir, const ta_tree_choice *choice)
{
    if (choice->condition == 0 || choice->consequent == 0 || choice->alternative == 0) return 0;
    uint8_t type = ta_tree_join(ir, choice->consequent, choice->alternative);
    if (type == 0 || type == TA_VOID) return 0;
    return ta_ir_if(ir, (ta_ir_if_fields){.type = type, .site = choice->site, .condition = choice->condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){choice->consequent}, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){choice->alternative}, 1}})});
}

/* One step of a logical chain: left && right, left || right or left ?? right, by the operator's
 * symbol. The left value is kept while it is tested; the right is evaluated only in its arm. */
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
    if (!ta_tree_scalar(type) || type == TA_NULL) return 0;
    ta_tree_kept kept;
    if (input->symbol == TA_GRAMMAR_TOKEN_QUESTION_QUESTION) {
        /* A number, a string or a boolean is never nullish. */
        if (type != TA_DYNAMIC) return left;
        uint32_t test = ta_tree_nullish(ir, ta_tree_keep(lowering, left, &kept), &kept);
        if (test == 0) return 0;
        return ta_tree_choose(ir, &(ta_tree_choice){test, right, ta_tree_kept_value(ir, &kept), input->site});
    }
    uint32_t keep = ta_tree_keep(lowering, left, &kept);
    if (keep == 0) return 0;
    uint32_t test = ta_tree_truth(lowering, keep, input->site);
    if (input->symbol == TA_GRAMMAR_TOKEN_AMPERSAND_AMPERSAND)
        return ta_tree_choose(ir, &(ta_tree_choice){test, right, ta_tree_kept_value(ir, &kept), input->site});
    return ta_tree_choose(ir, &(ta_tree_choice){test, ta_tree_kept_value(ir, &kept), right, input->site});
}

/* A logical chain of one operator: the grammar keeps a && b && c flat, as the binary operators. */
static bool ta_tree_logical_chain(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count < 2) return false;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    uint32_t result = values.nodes[0], next = 1;
    do {
        /* ?? next to && or || unparenthesized is an early error (ECMA-262, 13.13): the token
         * compiler reports it. */
        ta_grammar_symbol operand = ta_symbol(lowering->syntax, cursor);
        if ((frame->symbol == TA_GRAMMAR_nullish_expression) ?
            (operand == TA_GRAMMAR_logical_and_expression || operand == TA_GRAMMAR_logical_or_expression) :
            operand == TA_GRAMMAR_nullish_expression) return false;
        if (ta_field(lowering->syntax, cursor) != TA_GRAMMAR_FIELD_operator) continue;
        if (next == values.count) return false;
        result = ta_tree_logical(lowering, &(ta_tree_logical_input){ta_symbol(lowering->syntax, cursor), result,
            values.nodes[next++], ta_tree_site(lowering, &child)});
        if (result == 0) return false;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return next == values.count && ta_tree_push(lowering, result);
}

/* condition ? consequence : alternative. */
static bool ta_tree_conditional(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count != 3) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t test = ta_tree_truth(lowering, values.nodes[0], site);
    return ta_tree_push(lowering, ta_tree_choose(&lowering->ir, &(ta_tree_choice){test, values.nodes[1], values.nodes[2], site}));
}

/* The comma operator: each value but the last dropped. */
static bool ta_tree_comma(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    if (values.count == 0) return false;
    enum { TA_TREE_COMMA_MAX = 64 };
    uint32_t body[TA_TREE_COMMA_MAX];
    if (values.count > TA_TREE_COMMA_MAX) return false;
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        uint8_t type = ir->nodes[value].type;
        if (index + 1 == values.count) {
            if (type == TA_VOID) return false;
            body[index] = value;
        } else body[index] = type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
    }
    uint8_t type = ir->nodes[values.nodes[values.count - 1]].type;
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = type, .body = {body, values.count}}));
}

/* A prefix operator: its argument walked; typeof of a name the function does not hold is not
 * lowered yet (it must not throw for an undeclared global), but a session variable's read never
 * throws. */
static bool ta_tree_unary_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage operator = frame->node, argument = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument)) return false;
    frame->state[0] = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    if (frame->state[0] == TA_GRAMMAR_kw_typeof &&
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&argument) == TA_GRAMMAR_identifier &&
        ta_tree_resolve(lowering, &argument).kind != TA_TREE_NAME_LOCAL &&
        ta_tree_session_name(lowering, ta_tree_text(lowering, &argument)).kind != TA_TREE_NAME_SESSION) return false;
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
    case TA_GRAMMAR_TOKEN_EXCLAMATION:
        return ta_tree_negated(ir, ta_tree_truth(lowering, value, site), true);
    case TA_GRAMMAR_kw_void:
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){
            type == TA_VOID ? value : ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}), ta_tree_undefined(ir)}, 2}});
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
        if (type == TA_NUMBER) return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_NEG, .type = TA_NUMBER, .operand = value});
        value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NEGATE, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){value}, 1}});
        return type == TA_DYNAMIC ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    case TA_GRAMMAR_unary_plus:
        if (type == TA_NUMBER) return value;
        if (type == TA_BOOLEAN || type == TA_NULL)
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = value});
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = type == TA_STRING ?
            TA_INTRINSIC_STRING_TO_NUMBER : TA_INTRINSIC_VALUE_NUMERIC_PLUS, .type = TA_NUMBER, .site = site,
            .arguments = {(uint32_t[]){value}, 1}});
    case TA_GRAMMAR_TOKEN_TILDE:
        if (type == TA_NUMBER) {
            uint32_t word = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_OP_I32_XOR, .type = TA_BOOLEAN,
                .left = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_NUMBER_INT32, .type = TA_BOOLEAN,
                    .site = site, .arguments = {(uint32_t[]){value}, 1}}), .right = ta_tree_word(ir, -1)});
            return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
        }
        value = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_BIT_NOT, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){value}, 1}});
        return type == TA_DYNAMIC ? value : ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_REINTERPRET_I64, .type = TA_NUMBER, .operand = value});
    default: return 0;
    }
}

static bool ta_tree_unary_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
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
enum { TA_TREE_TARGET_LOCAL = 0, TA_TREE_TARGET_MEMBER = 1, TA_TREE_TARGET_PATTERN = 2 };

/* An assignment: the target settled on entering (its row of ta_assignment_operators in state[0],
 * its kind in state[1]), the right side walked, the write made on leaving. */
static bool ta_tree_assignment_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage left = frame->node, operator = frame->node;
    ta_tree_name name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator)) return false;
    /* A member target (o.p, o[k], o.a.b) is written on leaving (ta_tree_member_assignment); [a, b] = v
     * and ({a} = v) are destructuring assignments, bound by ta_tree_bind on leaving. */
    ta_grammar_symbol target = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&left);
    uint32_t kind = target == TA_GRAMMAR_member_or_call ? TA_TREE_TARGET_MEMBER :
        target == TA_GRAMMAR_array || target == TA_GRAMMAR_object ? TA_TREE_TARGET_PATTERN : TA_TREE_TARGET_LOCAL;
    if (kind == TA_TREE_TARGET_LOCAL && !ta_tree_writable(lowering, &left, &name)) return false;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&operator);
    size_t row = 0, rows = sizeof ta_assignment_operators / sizeof ta_assignment_operators[0];
    while (row < rows && ta_assignment_operators[row].symbol != symbol) ++row;
    if (row == rows || (kind == TA_TREE_TARGET_PATTERN && ta_assignment_operators[row].opcode != 0)) return false;
    frame->state[0] = (uint32_t)row;
    frame->state[1] = kind;
    frame->visit = TA_TREE_FIELD;
    frame->field = TA_GRAMMAR_FIELD_right;
    return true;
}

/* x ||= v, x &&= v and x ??= v of a local: x is read, tested, and written only in the arm that
 * assigns (input->left is unused: the local is the left side). */
static bool ta_tree_logical_assignment(ta_tree_lowering *lowering, const ta_tree_logical_input *input, const ta_tree_name *name)
{
    ta_ir *ir = &lowering->ir;
    uint32_t value = input->right;
    uint8_t type = ir->nodes[value].type;
    if (type != name->type && !(name->type == TA_DYNAMIC && ta_tree_scalar(type))) return false;
    if (!ta_tree_scalar(name->type) || name->type == TA_NULL) return false;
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

/* The slot the resolve pass predicts for the property at node (the members table: its receiver's
 * shape lists the name), or -1. */
static int32_t ta_tree_predicted_slot(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *property)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t member = ta_resolve_find((ta_resolve_table){resolved->members, resolved->member_count, sizeof *resolved->members},
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)property));
    return member == TA_RESOLVE_NONE ? -1 : (int32_t)resolved->members[member].ordinal;
}

/* The slot the resolve pass predicts for a member target's last property (o.a.p: p), or -1. */
static int32_t ta_tree_target_slot(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *left)
{
    tinyparse_tree_cursor_storage tail = *left, last = {0};
    bool found = false;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&tail)) return -1;
    do {
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&tail) != TA_GRAMMAR_call_tail) continue;
        last = tail;
        found = true;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&tail));
    if (!found || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &last) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&last) != TA_GRAMMAR_identifier_name) return -1;
    return ta_tree_predicted_slot(lowering, &last);
}

/* o.p = v and o.p op= v (13.15.2): the object and the key are evaluated before the value, and
 * PROPERTY_WRITE gives the value written. A compound one keeps both in temporaries for its read.
 * A property the receiver's shape lists is read with shape_read and written with shape_write at its
 * predicted slot, its key the interned name. A logical assignment to a member is not lowered yet. */
static bool ta_tree_member_assignment(ta_tree_lowering *lowering, const ta_tree_frame *frame, const tinyparse_tree_cursor_storage *left)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint8_t opcode = ta_assignment_operators[frame->state[0]].opcode;
    if (values.count != 1 || ta_logical_opcode(opcode) || !ta_tree_operand(ir->nodes[values.nodes[0]].type)) return false;
    uint32_t site = ta_tree_site(lowering, &frame->node), value = values.nodes[0];
    ta_tree_reference member;
    if (!ta_tree_member_reference(lowering, left, &member) || !ta_tree_operand(ir->nodes[member.object].type) ||
        !ta_tree_operand(ir->nodes[member.key].type)) return false;
    int32_t slot = ir->nodes[member.key].type == TA_STRING && ir->nodes[member.key].kind == TA_IR_I32_CONST ?
        ta_tree_target_slot(lowering, left) : -1;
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
            value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, site});
            if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
        }
        uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_WRITE,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){object, member.key, ta_tree_word(ir, slot),
                ta_ir_box(ir, value, site)}, 4}});
        if (ta_tree_discarded(lowering)) written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = written});
        return ta_tree_push(lowering, written);
    }
    uint32_t object = ta_ir_box(ir, member.object, site), key = ta_ir_box(ir, member.key, site);
    if (opcode != 0) {
        uint32_t kept_object = ta_tree_temporary(lowering, TA_DYNAMIC), kept_key = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (kept_object == UINT32_MAX || kept_key == UINT32_MAX) return false;
        object = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_object, .variable = TA_DYNAMIC, .value = object});
        key = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept_key, .variable = TA_DYNAMIC, .value = key});
        uint32_t read = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_object, .type = TA_DYNAMIC}),
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept_key, .type = TA_DYNAMIC})}, 2}});
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, site});
        if (value == 0 || !ta_tree_operand(ir->nodes[value].type)) return false;
    }
    uint32_t written = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE,
        .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){object, key, ta_ir_box(ir, value, site)}, 3}});
    if (ta_tree_discarded(lowering)) written = ta_ir_drop(ir, (ta_ir_drop_fields){.value = written});
    return ta_tree_push(lowering, written);
}

static bool ta_tree_assignment_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage left = frame->node;
    if (frame->state[1] == TA_TREE_TARGET_MEMBER)
        return ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left) && ta_tree_member_assignment(lowering, frame, &left);
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_tree_name name;
    if (values.count != 1 || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_left, &left)) return false;
    if (frame->state[1] == TA_TREE_TARGET_PATTERN) return ta_tree_destructure(lowering, &left, values.nodes[0]);
    if (!ta_tree_writable(lowering, &left, &name)) return false;
    uint8_t opcode = ta_assignment_operators[frame->state[0]].opcode;
    uint32_t value = values.nodes[0];
    if (ta_logical_opcode(opcode) && name.kind != TA_TREE_NAME_LOCAL) return false; /* Not lowered yet. */
    if (ta_logical_opcode(opcode)) return ta_tree_logical_assignment(lowering, &(ta_tree_logical_input){
        ta_assignment_operators[frame->state[0]].symbol, 0, values.nodes[0], ta_tree_site(lowering, &frame->node)}, &name);
    if (opcode != 0) {
        uint32_t read = ta_tree_name_read(lowering, &name);
        value = ta_tree_operation(lowering, &(ta_tree_operation_input){opcode, read, value, ta_tree_site(lowering, &frame->node)});
    }
    return ta_tree_write(lowering, &name, value);
}

/* ++ and -- of a local, a cell or a module binding of number or dynamic type: prefix or postfix by the operator's place. */
static bool ta_tree_update(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage argument = frame->node, child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    ta_tree_name name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_argument, &argument) || !ta_tree_writable(lowering, &argument, &name) ||
        (name.type != TA_NUMBER && name.type != TA_DYNAMIC) || !tinyparse_tree_cursor_goto_first_child(cursor)) return false;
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
        ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = increment ? TA_OP_F64_ADD : TA_OP_F64_SUB, .type = TA_NUMBER,
            .left = old, .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})}) :
        ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_UPDATE, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){old, ta_tree_word(ir, increment ? 1 : -1)}, 2}});
    if (prefix || discarded) return ta_tree_write(lowering, &name, value);
    uint32_t write = ta_tree_name_write(lowering, &name, value);
    if (write == 0) return false;
    uint32_t result = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = saved, .type = name.type});
    return ta_tree_push(lowering, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = name.type, .body = {(uint32_t[]){write, result}, 2}}));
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
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&first) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments) return false;
    ta_tree_name name = ta_tree_resolve(lowering, &head);
    if (name.kind != TA_TREE_NAME_FUNCTION) return false;
    const ta_function *callee = &lowering->program->functions[name.index];
    if (callee == lowering->body->function) return false;
    frame->state[0] = name.index;
    return true;
}

/* What a call through the dispatch driver calls: a method with its receiver, a function with
 * undefined. */
typedef struct {
    uint32_t receiver, callee;
} ta_tree_dispatch_target;

/* A call through the dispatch driver: the receiver, the callee, the arguments boxed and undefined up
 * to the image's frame width, and the count. 0 refuses: more arguments than the frame holds. */
static uint32_t ta_tree_dispatch(ta_tree_lowering *lowering, const ta_tree_frame *frame, ta_tree_dispatch_target target)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t arity = lowering->program->arity, site = ta_tree_site(lowering, &frame->node);
    if (target.receiver == 0 || target.callee == 0 || values.count > arity || arity + 3 > TA_MAX_LOCALS) return 0;
    uint32_t arguments[TA_MAX_LOCALS + 3];
    arguments[0] = target.receiver;
    arguments[1] = target.callee;
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        uint8_t type = ir->nodes[value].type;
        if (!ta_tree_operand(type)) return 0;
        arguments[2 + index] = type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
    }
    for (uint32_t index = values.count; index < arity; ++index) arguments[2 + index] = ta_tree_undefined(ir);
    arguments[2 + arity] = ta_tree_word(ir, (int32_t)values.count);
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = site, .arguments = {arguments, arity + 3}});
}

/* Whether a direct call of callee takes these arguments: as many as its parameters, each of the
 * parameter's type or boxed into a dynamic one, and its code or its signature settled (a callee
 * whose result is still inferred, as in mutual recursion, has neither). */
static bool ta_tree_direct(const ta_tree_lowering *lowering, const ta_function *callee, ta_ir_children values)
{
    /* A generator's or an async function's call makes its object or promise in its general entry. */
    if (values.count != callee->parameter_count || !ta_plain_parameters(callee) || callee->generator || callee->async ||
        (callee->infer_result && callee->code.data == NULL)) return false;
    for (uint32_t index = 0; index < values.count; ++index) {
        uint8_t type = lowering->ir.nodes[values.nodes[index]].type, want = callee->parameter_types[index];
        if (type != want && !(want == TA_DYNAMIC && ta_tree_operand(type))) return false;
    }
    return true;
}

/* A call of a top-level function by its name: direct when the arguments fit its signature, else its
 * general entry through the dispatch driver, with undefined as the receiver: other argument types,
 * other counts, defaults or rest, a callee not compiled yet. */
static bool ta_tree_call_leave(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t definition)
{
    ta_program *program = lowering->program;
    const ta_function *callee = &program->functions[definition];
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    if (!ta_tree_direct(lowering, callee, values)) {
        if (!ta_address_definition(program, definition)) return false;
        uint32_t function = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
            .i32 = (int32_t)(TA_FIRST_GUEST_SLOT + definition), .type = TA_FUNCTION}), site);
        return ta_tree_push(lowering, ta_tree_dispatch(lowering, frame, (ta_tree_dispatch_target){ta_tree_undefined(ir), function}));
    }
    uint32_t arguments[TA_MAX_LOCALS];
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        arguments[index] = ir->nodes[value].type == callee->parameter_types[index] ? value : ta_ir_box(ir, value, site);
    }
    return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = definition,
        .type = callee->result_type, .site = site, .arguments = {arguments, values.count}}));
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
    ta_tree_frame *chain = &lowering->frames[lowering->frame_count - 2];
    return chain->symbol == TA_GRAMMAR_member_or_call && chain->state[1] == TA_TREE_CHAIN_VALUE ? chain : NULL;
}

/* Whether the tail after node is a call: its first child the arguments. */
static bool ta_tree_called(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage next = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&next;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    } while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    return tinyparse_tree_cursor_goto_first_child(cursor) && ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_arguments;
}

/* A read of key from a tagged receiver: by name (an interned string) or by a computed key. */
static uint32_t ta_tree_member_read(ta_tree_lowering *lowering, const ta_tree_frame *chain, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t receiver = lowering->values[chain->values], key = chain->state[0];
    if (ir->nodes[key].type == TA_STRING && ir->nodes[key].kind == TA_IR_I32_CONST)
        return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_READ_FIELD, .type = TA_DYNAMIC,
            .site = site, .arguments = {(uint32_t[]){receiver, key}, 2}});
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
        .site = site, .arguments = {(uint32_t[]){receiver, key}, 2}});
}

/* A member's key, and the slot its receiver's shape predicts for it (-1 for none). */
typedef struct { uint32_t key; int32_t slot; } ta_tree_member_key;

/* A member's key settled: read now (by its predicted slot when there is one), or kept for the call
 * that follows. */
static bool ta_tree_member(ta_tree_lowering *lowering, ta_tree_frame *frame, ta_tree_member_key member)
{
    uint32_t key = member.key;
    int32_t slot = member.slot;
    ta_tree_frame *chain = ta_tree_chain(lowering);
    if (chain == NULL || key == 0 || chain->state[0] != 0) return false;
    uint32_t receiver = lowering->values[chain->values];
    /* A receiver of a known type (a string's length, a closure's name) is read as a tagged one. */
    if (!ta_tree_operand(lowering->ir.nodes[receiver].type)) return false;
    receiver = ta_ir_box(&lowering->ir, receiver, ta_tree_site(lowering, &frame->node));
    lowering->values[chain->values] = receiver;
    chain->state[0] = key;
    if (ta_tree_called(lowering, &frame->node)) return true;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    lowering->values[chain->values] = slot < 0 ? ta_tree_member_read(lowering, chain, site) :
        ta_tree_intrinsic(&lowering->ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
            .type = TA_DYNAMIC, .site = site, .arguments = {(uint32_t[]){receiver, key, ta_tree_word(&lowering->ir, slot)}, 3}});
    chain->state[0] = 0;
    return lowering->values[chain->values] != 0;
}

/* Math.m(arguments) (21.3.2), where Math is the global and m one of ta_math_methods but fround: its
 * operation on the operands' numbers; and Number(value) (21.1.1.1): its value as a number. The
 * callee is settled on entering, and Math, m and Number are never read. A Math method so called is
 * the first body's of a kernel, which runs only while every method it calls is the original
 * (ta_tree_math_guard, d-patched-builtins); Number is not guarded, as the token compiler did not. */
enum { TA_TREE_MATH_NUMBER = 0xffff };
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
    if (number) { /* Number(value): its first tail is the call. */
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_arguments) return false;
        frame->state[0] = TA_TREE_MATH_NUMBER;
        return true;
    }
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) != TA_GRAMMAR_TOKEN_DOT ||
        !ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name ||
        !ta_tree_called(lowering, &tail)) return false;
    if (lowering->math_generic || lowering->generic == NULL) return false;
    for (size_t row = 0; row < sizeof ta_math_methods / sizeof ta_math_methods[0]; ++row) {
        if (ta_math_methods[row].opcode == TA_OP_F32_DEMOTE_F64 ||
            !ta_tree_name_is(lowering, &property, ta_text(ta_math_methods[row].name))) continue;
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){lowering->reader, lowering->body},
                (ta_string_request){.literal = (ta_token){.kind = TA_WORD, .text = ta_tree_text(lowering, &property)}}, &offset))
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
        return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = value});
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

/* The call: every argument evaluated in order, then the ones the method reads converted to numbers
 * in order (7.1.4), then the operation. When a conversion may run guest code or an argument is not
 * read, the arguments go to temporaries first, so no conversion runs before a later argument. */
static bool ta_tree_math_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_tree_frame *chain = &lowering->frames[lowering->frame_count - 2];
    if (frame->state[0] == 0) return ta_tree_values(lowering, frame).count == 0;
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    bool conversion = chain->state[0] == TA_TREE_MATH_NUMBER;
    uint8_t kind = conversion ? TA_MATH_UNARY : ta_math_methods[chain->state[0]].kind;
    uint8_t opcode = conversion ? 0 : ta_math_methods[chain->state[0]].opcode;
    uint32_t site = ta_tree_site(lowering, &frame->node), count = values.count;
    uint32_t read = kind == TA_MATH_HOST ? 0 : kind == TA_MATH_FOLD ? count :
        kind == TA_MATH_UNARY || opcode != TA_OP_I32_MUL ? 1 : 2;
    if (read > count) read = count;
    bool spill = count > read;
    for (uint32_t index = 0; index < count; ++index)
        if (!ta_tree_math_primitive(ir->nodes[values.nodes[index]].type) && count > 1) spill = true;
    if (count > TA_MAX_LOCALS) return false;
    uint32_t operands[TA_MAX_LOCALS], body[TA_MAX_LOCALS + 1], statements = 0;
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
        uint32_t arity = opcode == TA_OP_I32_MUL ? 2 : 1;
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
        result = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = word});
    } else if (read == 0) {
        result = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = conversion ? 0.0 : opcode == TA_OP_F64_MIN ? 1.0 / 0.0 :
            opcode == TA_OP_F64_MAX ? -1.0 / 0.0 : ta_binary64_nan()});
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
    uint8_t owner, intrinsic, result, arity;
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
        if (symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
            symbol != TA_GRAMMAR_TOKEN_COMMA && symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment &&
            symbol != TA_GRAMMAR_block_comment) ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return count;
}

/* The row of the method named by property that the call after tail makes on receiver, + 1, or 0. */
static uint32_t ta_tree_collection_method(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *tail,
    uint8_t receiver)
{
    if (receiver != TA_MAP && receiver != TA_SET) return 0;
    tinyparse_tree_cursor_storage property = *tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return 0;
    int32_t count = ta_tree_call_arguments(lowering, tail);
    for (size_t row = 0; row < sizeof ta_tree_collection_methods / sizeof ta_tree_collection_methods[0]; ++row)
        if (ta_tree_collection_methods[row].owner == receiver && (int32_t)ta_tree_collection_methods[row].arity == count &&
            ta_tree_name_is(lowering, &property, ta_text(ta_tree_collection_methods[row].name))) return (uint32_t)row + 1;
    return 0;
}

/* The intrinsic call of a collection method chosen at its member (chain->state[2]). */
static uint32_t ta_tree_collection_call(ta_tree_lowering *lowering, ta_tree_frame *chain, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    size_t row = chain->state[2] - 1;
    uint32_t site = ta_tree_site(lowering, &frame->node), arguments[3];
    if (values.count != ta_tree_collection_methods[row].arity) return 0;
    arguments[0] = lowering->values[chain->values];
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        if (!ta_tree_operand(ir->nodes[value].type)) return 0;
        arguments[1 + index] = ir->nodes[value].type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
    }
    chain->state[0] = 0;
    chain->state[2] = 0;
    uint8_t result = ta_tree_collection_methods[row].result;
    uint32_t call = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = ta_tree_collection_methods[row].intrinsic,
        .type = result, .site = site, .arguments = {arguments, values.count + 1}});
    if (result != TA_VOID) return call;
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){call, ta_tree_undefined(ir)}, 2}});
}


static bool ta_tree_tail_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    if (ta_tree_settled_call(lowering)) return ta_tree_call_tail(lowering, frame);
    if (ta_tree_math_chain(lowering)) return ta_tree_math_tail(lowering, frame);
    if (ta_tree_chain(lowering) == NULL) return false;
    tinyparse_tree_cursor_storage first = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&first;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    switch (ta_symbol(lowering->syntax, cursor)) {
    case TA_GRAMMAR_TOKEN_DOT: {
        tinyparse_tree_cursor_storage property = frame->node;
        if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property)) return false;
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) == TA_GRAMMAR_private_property_identifier) {
            frame->visit = TA_TREE_NONE; /* o.#x: its private name's symbol (lower-tree-class.c). */
            return ta_tree_member(lowering, frame, (ta_tree_member_key){ta_tree_private_name(lowering, &property), -1});
        }
        if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
        ta_bytes name = ta_tree_text(lowering, &property);
        for (size_t at = 0; at < name.length; ++at) if (name.data[at] == '\\') return false;
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = (ta_token){.kind = TA_WORD, .text = name}}, &offset))
            return false;
        frame->visit = TA_TREE_NONE;
        ta_tree_frame *chain = ta_tree_chain(lowering);
        uint32_t method = chain->state[0] == 0 ?
            ta_tree_collection_method(lowering, &frame->node, lowering->ir.nodes[lowering->values[chain->values]].type) : 0;
        if (method != 0) { /* The receiver and the method wait for the call (ta_tree_collection_call). */
            chain->state[0] = ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
            chain->state[2] = method;
            return chain->state[0] != 0;
        }
        return ta_tree_member(lowering, frame, (ta_tree_member_key){
            ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING}),
            ta_tree_predicted_slot(lowering, &property)});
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
    default: return false; /* ?. and a tagged template are not lowered yet. */
    }
}

/* A call of the chain's value: a method with its receiver, or a function with undefined, through the
 * dispatch driver. */
static uint32_t ta_tree_value_call(ta_tree_lowering *lowering, ta_tree_frame *chain, const ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    uint32_t site = ta_tree_site(lowering, &frame->node);
    ta_tree_dispatch_target target;
    if (chain->state[0] != 0) {
        uint32_t kept = ta_tree_temporary(lowering, TA_DYNAMIC);
        if (kept == UINT32_MAX) return 0;
        target.receiver = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = kept, .variable = TA_DYNAMIC,
            .value = lowering->values[chain->values]});
        lowering->values[chain->values] = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC});
        target.callee = ta_tree_member_read(lowering, chain, site);
        chain->state[0] = 0;
    } else {
        target.receiver = ta_tree_undefined(ir);
        target.callee = lowering->values[chain->values];
        if (!ta_tree_operand(ir->nodes[target.callee].type)) return 0;
        if (ir->nodes[target.callee].type != TA_DYNAMIC) target.callee = ta_ir_box(ir, target.callee, site);
    }
    return ta_tree_dispatch(lowering, frame, target);
}

static bool ta_tree_tail_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_tree_frame *chain = ta_tree_chain(lowering);
    if (chain == NULL && lowering->frames[lowering->frame_count - 2].state[1] == TA_TREE_CHAIN_MATH)
        return ta_tree_math_leave(lowering, frame);
    if (chain == NULL) {
        /* A direct call's tail: the call, made here; the chain reads its value from now on. */
        ta_tree_frame *direct = &lowering->frames[lowering->frame_count - 2];
        if (direct->state[1] == TA_TREE_CHAIN_LIBRARY) {
            if (!ta_tree_library_call(lowering, frame, direct->state[0])) return false;
        } else if (direct->state[1] != TA_TREE_CHAIN_DIRECT || !ta_tree_call_leave(lowering, frame, direct->state[0])) return false;
        direct->state[0] = 0;
        direct->state[1] = TA_TREE_CHAIN_VALUE;
        return true;
    }
    if (frame->state[0] == 0) return values.count == 0; /* A member read on entering. */
    if (frame->state[0] == 1) { /* A computed key: a scalar, or a symbol boxed (o[Symbol.species]). */
        if (values.count != 1) return false;
        uint32_t key = values.nodes[0];
        if (lowering->ir.nodes[key].type == TA_SYMBOL) key = ta_ir_box(&lowering->ir, key, ta_tree_site(lowering, &frame->node));
        return ta_tree_scalar(lowering->ir.nodes[key].type) && ta_tree_member(lowering, frame, (ta_tree_member_key){key, -1});
    }
    uint32_t call = chain->state[2] != 0 ? ta_tree_collection_call(lowering, chain, frame) : ta_tree_value_call(lowering, chain, frame);
    lowering->values[chain->values] = call;
    return call != 0;
}

/* Whether the tail after head is .construct, read and not called: Reflect.construct as a value. */
static bool ta_tree_reflect_construct(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head)
{
    tinyparse_tree_cursor_storage tail = *head;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    } while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    tinyparse_tree_cursor_storage property = tail;
    return ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) &&
        ta_tree_name_is(lowering, &property, ta_text("construct")) && !ta_tree_called(lowering, &tail);
}

static bool ta_tree_chain_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    uint32_t logged = ta_tree_arguments_log(lowering, &frame->node);
    if (logged != 0) { frame->visit = TA_TREE_NONE; frame->state[0] = 0; frame->state[1] = 0; return ta_tree_push(lowering, logged); }
    tinyparse_tree_cursor_storage first = frame->node; /* super's chains are the classes' (lower-tree-class.c). */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &first) && ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&first) == TA_GRAMMAR_kw_super)
        return ta_tree_super_chain(lowering, frame);
    if (ta_tree_call_enter(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_DIRECT;
        return true;
    }
    if (ta_tree_library_callee(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_LIBRARY;
        return true;
    }
    if (ta_tree_math_enter(lowering, frame)) {
        frame->state[1] = TA_TREE_CHAIN_MATH;
        return true;
    }
    frame->state[0] = 0;
    frame->state[1] = TA_TREE_CHAIN_VALUE;
    tinyparse_tree_cursor_storage head = frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    if (ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&head) != TA_GRAMMAR_identifier) return true;
    /* A global or a module binding (Math.max, console.log, Number(x)) is read as ta_tree_read reads
     * it, and its members and calls are the generic ones. A top-level function as a value is not. */
    ta_tree_name name = ta_tree_resolve(lowering, &head);
    if (name.kind == TA_TREE_NAME_FUNCTION) return false;
    if (name.kind == TA_TREE_NAME_NONE && ta_tree_name_is(lowering, &head, ta_text("Reflect")) &&
        ta_tree_reflect_construct(lowering, &head))
        return ta_tree_unsupported(lowering, &frame->node, "Reflect.construct as a value waits for the library image (d-effect-natives)");
    return true;
}

/* A chain of a value leaves one value, its last tail's. */
static bool ta_tree_chain_leave(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    return frame->state[0] == 0 && lowering->value_count == frame->values + 1 && lowering->values[frame->values] != 0 &&
        ta_tree_push(lowering, lowering->values[frame->values]);
}

static bool ta_tree_literal_enter(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)lowering;
    (void)frame;
    return false;
}

/* new C and new C(arguments) (13.3.5): the collections' constructors with no arguments are their
 * intrinsics; any other constructor is evaluated once, as both the target and new.target, and
 * called through the construct driver (the call site UINT32_MAX) with the arguments boxed and
 * undefined up to the image's frame width, and the count. */
static const struct {
    const char *name;
    uint8_t intrinsic, type;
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
    /* An argument list with something in it (more than its parentheses) is not the empty one. */
    if (ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) {
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
        if (tinyparse_tree_cursor_goto_first_child(cursor))
            do {
                ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
                if (symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
                    symbol != TA_GRAMMAR_Space && symbol != TA_GRAMMAR_line_comment && symbol != TA_GRAMMAR_block_comment)
                    return true;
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
    if (values.count == 0 || values.count - 1 > arity || arity + 3 > TA_MAX_LOCALS) return false;
    uint32_t arguments[TA_MAX_LOCALS + 3];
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

/* A template's text between two delimiters, cooked into an image literal (ECMA-262, 13.2.8.6). */
static uint32_t ta_tree_template_text(ta_tree_lowering *lowering, ta_bytes text)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){lowering->reader, lowering->body}, (ta_string_request){.literal = (ta_token){.kind = TA_TEMPLATE_CHUNK, .text = text}}, &offset))
        return 0;
    return ta_ir_i32_const(&lowering->ir, (ta_ir_i32_const_fields){.i32 = (int32_t)offset, .type = TA_STRING});
}

/* A part of a template appended to what came before: each substitution converted with ToString as
 * it is reached, so the conversions run left to right between the substitutions' own effects. */
typedef struct {
    uint32_t prefix, part, site;
} ta_tree_template_part;

static uint32_t ta_tree_template_append(ta_tree_lowering *lowering, ta_tree_template_part input)
{
    ta_ir *ir = &lowering->ir;
    uint32_t prefix = input.prefix, part = input.part, site = input.site;
    if (part == 0) return 0;
    uint8_t type = ir->nodes[part].type;
    if (type != TA_STRING) {
        if (!ta_tree_operand(type)) return 0;
        part = ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_COERCE, .type = TA_STRING,
            .site = site, .arguments = {(uint32_t[]){type == TA_DYNAMIC ? part : ta_ir_box(ir, part, site)}, 1}});
    }
    if (prefix == 0) return part;
    return ta_tree_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CONCAT, .type = TA_STRING,
        .site = site, .arguments = {(uint32_t[]){prefix, part}, 2}});
}

/* A template literal (not tagged: a tagged one is its call tail's): its substitutions walked, then
 * the text between delimiters and each substitution's string joined in order. The text is the
 * source between the opening backtick or a substitution's } and the next ${ or closing backtick,
 * whatever chunks the grammar splits it into. */
static bool ta_tree_template(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir_children values = ta_tree_values(lowering, frame);
    ta_bytes whole = ta_tree_text(lowering, &frame->node);
    uint32_t base = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&frame->node);
    uint32_t site = ta_tree_site(lowering, &frame->node), result = 0, next = 0, text = 1;
    if (whole.length < 2) return false;
    tinyparse_tree_cursor_storage child = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (symbol != TA_GRAMMAR_template_substitution && symbol != TA_GRAMMAR_TOKEN_BACKTICK) continue;
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor) - base;
        if (start > text) {
            result = ta_tree_template_append(lowering, (ta_tree_template_part){result,
                ta_tree_template_text(lowering, (ta_bytes){whole.data + text, start - text}), site});
            if (result == 0) return false;
        }
        if (symbol == TA_GRAMMAR_TOKEN_BACKTICK) break;
        if (next == values.count) return false;
        result = ta_tree_template_append(lowering, (ta_tree_template_part){result, values.nodes[next++], site});
        if (result == 0) return false;
        text = tinyparse_tree_cursor_end_byte(cursor) - base;
    }
    if (next != values.count) return false;
    if (result == 0) result = ta_tree_template_text(lowering, (ta_bytes){whole.data + 1, 0});
    return result != 0 && ta_tree_push(lowering, result);
}

/* An array literal (ECMA-262, 13.2.4): a new array, then each element appended in order, boxed, and
 * each elision a hole (a comma after [ or after another comma). A spread element stays the token
 * compiler's for now. */
static bool ta_tree_array(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t site = ta_tree_site(lowering, &frame->node), next = 0;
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
            if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner) &&
                ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_spread_element) return false;
            if (next == values.count) return false;
            uint32_t value = values.nodes[next++];
            uint8_t type = ir->nodes[value].type;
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
static bool ta_tree_undefined_keyword(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    (void)frame;
    return ta_tree_push(lowering, ta_tree_undefined(&lowering->ir));
}

static const ta_tree_case ta_tree_expression_rows[] = {
    {TA_GRAMMAR_new_expression, TA_TREE_WALKED, ta_tree_new_enter, ta_tree_new_leave},
    {TA_GRAMMAR_kw_new, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_number, TA_TREE_OPAQUE, NULL, ta_tree_number},
    {TA_GRAMMAR_string, TA_TREE_OPAQUE, NULL, ta_tree_string},
    {TA_GRAMMAR_identifier, TA_TREE_WALKED, NULL, ta_tree_identifier},
    {TA_GRAMMAR_parenthesized_expression, TA_TREE_WALKED, NULL, NULL},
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
    /* Object literals are not lowered yet: refused where the walk meets one. As the left side of =
     * an object or an array is a pattern, which the walk does not enter (ta_tree_assignment_enter). */
    {TA_GRAMMAR_object, TA_TREE_WALKED, ta_tree_literal_enter, NULL},
    {TA_GRAMMAR_object_member, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_pair, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_update_expression, TA_TREE_WALKED, ta_tree_update, NULL},
    {TA_GRAMMAR_member_or_call, TA_TREE_WALKED, ta_tree_chain_enter, ta_tree_chain_leave},
    {TA_GRAMMAR_call_tail, TA_TREE_WALKED, ta_tree_tail_enter, ta_tree_tail_leave},
    {TA_GRAMMAR_TOKEN_DOT, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LEFT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_RIGHT_BRACKET, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_identifier_name, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_arguments, TA_TREE_WALKED, NULL, NULL},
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
    {TA_GRAMMAR_kw_void, TA_TREE_WALKED, NULL, NULL},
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
};
const ta_tree_cases ta_tree_expression_cases = {ta_tree_expression_rows,
                                                sizeof ta_tree_expression_rows / sizeof ta_tree_expression_rows[0]};
