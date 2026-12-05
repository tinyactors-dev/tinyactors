/* Lowering of calls: inlined bodies, scalar calls, iterable and general arguments, private and
 * callback calls, closing an expression. */
#include "compiler-internal.h"

/* Inline only straight-line scalar leaves. Each actual argument is evaluated
 * once before the copied body, and its temporary is visible only to the copy. */
bool ta_leaf_expression(const ta_function *function)
{
    size_t position = 0;
    ta_bytes code = function->code;
    if (function->local_count != 0 || function->result_type == TA_VOID ||
        code.length < 4 || code.length > 32 ||
        code.data[code.length - 3] != TA_OP_RETURN ||
        code.data[code.length - 2] != TA_OP_UNREACHABLE ||
        code.data[code.length - 1] != TA_OP_END) return false;
    size_t end = code.length - 3;
    while (position < end) {
        uint8_t opcode = code.data[position++];
        if (opcode == TA_OP_LOCAL_GET) {
            if (position == end || code.data[position++] >= function->parameter_count) return false;
        } else if (opcode == TA_OP_F64_CONST) {
            if (end - position < 8) return false;
            position += 8;
        } else if (opcode == TA_OP_I32_CONST) {
            if (position == end || code.data[position++] > 1) return false;
        } else if (opcode != TA_OP_I32_EQZ && opcode != TA_OP_F64_NEG &&
                   !(opcode >= TA_OP_F64_ADD && opcode <= TA_OP_F64_DIV) &&
                   !(opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE)) return false;
    }
    return true;
}

static bool ta_local_arguments(ta_bytes code, ta_arguments *arguments)
{
    size_t position = 0;
    for (uint32_t index = 0; index < arguments->count; ++index) {
        if (code.length - position < 2 || code.data[position++] != TA_OP_LOCAL_GET ||
            code.data[position] >= 0x80) /* A one-byte LEB128 index; a longer one takes the general path. */
            return false;
        arguments->slots[index] = code.data[position++];
    }
    return position == code.length;
}

ta_inline_exit ta_inline_branch_body(const ta_function *function, uint32_t first_writable)
{
    ta_bytes code = function->code;
    if (function->result_type == TA_VOID || function->result_type == TA_BIGINT || function->result_type == TA_NULL ||
        code.length < 4 || code.length > 192 ||
        code.data[code.length - 2] != TA_OP_UNREACHABLE || code.data[code.length - 1] != TA_OP_END)
        return TA_NO_INLINE;
    ta_inline_exit exit = code.data[code.length - 3] == TA_OP_RETURN ? TA_FALLTHROUGH : TA_RETURN_BLOCK;
    size_t position = 0;
    size_t end = code.length - 1;
    while (position < end) {
        uint8_t opcode = code.data[position++];
        switch (opcode) {
            case TA_OP_LOCAL_GET: case TA_OP_LOCAL_SET:
                if (position == end) return TA_NO_INLINE;
                uint32_t slot = code.data[position++];
                if (slot >= function->parameter_count + function->local_count ||
                    (opcode == TA_OP_LOCAL_SET && slot < first_writable)) return TA_NO_INLINE;
                break;
            case TA_OP_F64_CONST: if (end - position < 8) return TA_NO_INLINE; position += 8; break;
            case TA_OP_I32_CONST: if (position == end || code.data[position++] > 1) return TA_NO_INLINE; break;
            case TA_OP_BLOCK: case TA_OP_IF:
                if (position == end) return TA_NO_INLINE;
                uint8_t type = code.data[position++];
                if (type != TA_VOID && type != TA_BOOLEAN && type != TA_NUMBER) return TA_NO_INLINE;
                break;
            case TA_OP_RETURN:
                if (position != code.length - 2) exit = TA_RETURN_BLOCK;
                break;
            case TA_OP_ELSE: case TA_OP_END: case TA_OP_UNREACHABLE:
            case TA_OP_I32_EQZ: case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_DROP: case TA_OP_F64_NEG:
            case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
            case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_GT:
            case TA_OP_F64_LE: case TA_OP_F64_GE: break;
            default: return TA_NO_INLINE;
        }
    }
    return exit;
}

typedef struct {
    const ta_arguments *arguments;
    uint32_t first_local;
    bool branch_body;
} ta_inline_frame;

static void ta_copy_inline_body(ta_writer *writer, const ta_function *callee, ta_inline_frame frame)
{
    uint32_t depth = 0;
    if (frame.branch_body) {
        ta_write_byte(writer, TA_OP_BLOCK);
        ta_write_byte(writer, ta_wasm_type(callee->result_type));
    }
    size_t position = 0;
    size_t end = callee->code.length - (frame.branch_body ? 1u : 3u);
    while (position < end) {
        uint8_t opcode = callee->code.data[position++];
        if (opcode == TA_OP_LOCAL_GET || opcode == TA_OP_LOCAL_SET) {
            uint32_t slot = callee->code.data[position++];
            uint32_t replacement = slot < callee->parameter_count ? frame.arguments->slots[slot] :
                frame.first_local + slot - callee->parameter_count;
            ta_index_instruction(writer, opcode, replacement);
        } else if (opcode == TA_OP_RETURN) {
            ta_index_instruction(writer, TA_OP_BR, depth);
        } else {
            ta_write_byte(writer, opcode);
            size_t literal = 0;
            if (opcode == TA_OP_F64_CONST) literal = 8;
            else if (opcode == TA_OP_I32_CONST) literal = 1;
            else if (opcode == TA_OP_BLOCK || opcode == TA_OP_IF) {
                literal = 1;
                ++depth;
            } else if (opcode == TA_OP_END) {
                --depth;
            }
            ta_write(writer, (ta_bytes){callee->code.data + position, literal});
            position += literal;
        }
    }
    if (frame.branch_body) ta_write_byte(writer, TA_OP_END);
}

static void ta_call_scalar(ta_body *body, uint32_t index, size_t start)
{
    const ta_function *callee = &body->program->functions[index];
    ta_function *caller = body->function;
    uint32_t count = callee->parameter_count;
    uint32_t base = caller->parameter_count + caller->local_count;
    ta_arguments arguments = {.count = count};
    ta_buffer *output = body->writer.output;
    bool locals = ta_local_arguments((ta_bytes){output->data + start, output->length - start}, &arguments);
    uint32_t needed = callee->local_count + (locals ? 0u : count);
    bool leaf = ta_leaf_expression(callee);
    ta_inline_exit exit = leaf ? TA_FALLTHROUGH : ta_inline_branch_body(callee, count);
    if (callee == caller || needed > TA_MAX_LOCALS - base || !exit) {
        ta_call_definition(body, index);
        return;
    }
    if (locals) {
        /* The helper reads but does not write parameters. */
        output->length = start;
    } else {
        for (uint32_t parameter = 0; parameter < count; ++parameter) {
            arguments.slots[parameter] = base + parameter;
            caller->local_types[caller->local_count++] = callee->parameter_types[parameter];
        }
        for (uint32_t parameter = count; parameter != 0;)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, base + --parameter);
    }
    uint32_t first_local = caller->parameter_count + caller->local_count;
    for (uint32_t local = 0; local < callee->local_count; ++local)
        caller->local_types[caller->local_count++] = callee->local_types[local];
    ta_copy_inline_body(&body->writer, callee, (ta_inline_frame){&arguments, first_local, exit == TA_RETURN_BLOCK});
}

/* Keep general collection construction interruptible at every element.
 * Explicit iterator results are unobservable here, so read the cursor's
 * current value directly. */
void ta_loop_iterator_value(ta_body *body, uint32_t cursor, uint32_t value)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cursor);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_STEP);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(0)); /* End is distinct from a yielded undefined. */
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
}

static bool ta_collect_iterable(ta_reader *reader, ta_body *body, uint8_t kind)
{
    ta_function *fn = body->function;
    unsigned cursor = fn->parameter_count + fn->local_count, collection = cursor + 1;
    unsigned value = collection + 1;
    if (value >= TA_MAX_LOCALS) return ta_error(reader, "collection exceeds local limit");
    fn->local_types[fn->local_count++] = TA_ITERATOR;
    fn->local_types[fn->local_count++] = kind;
    fn->local_types[fn->local_count++] = TA_DYNAMIC;
    ta_integer(&body->writer, TA_ITER_OPTIONAL);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_MAKE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cursor);
    uint8_t make = kind == TA_MAP ? TA_INTRINSIC_MAP_NEW : TA_INTRINSIC_SET_NEW;
    uint8_t consume = kind == TA_MAP ? TA_INTRINSIC_MAP_CONSUME : TA_INTRINSIC_SET_CONSUME;
    if (ta_weak_collection_type(kind)) {
        make = kind == TA_WEAK_MAP ? TA_INTRINSIC_WEAK_MAP_NEW : TA_INTRINSIC_WEAK_SET_NEW;
        consume = kind == TA_WEAK_MAP ? TA_INTRINSIC_WEAK_MAP_CONSUME : TA_INTRINSIC_WEAK_SET_CONSUME;
    }
    ta_call_intrinsic(body, make);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, collection);
    ta_write_byte(&body->writer, TA_OP_BLOCK);
    ta_write_byte(&body->writer, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_LOOP);
    ta_write_byte(&body->writer, TA_VOID);
    ta_loop_iterator_value(body, cursor, value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, collection);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(body, consume);
    ta_index_instruction(&body->writer, TA_OP_BR, 0);
    ta_write_byte(&body->writer, TA_OP_END);
    ta_write_byte(&body->writer, TA_OP_END);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, collection);
    return true;
}

/* A known target can also receive missing, extra or differently typed
 * arguments. Move already-evaluated operands into its generic call frame. */
static bool ta_general_arguments(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator call = expr->operators[expr->count];
    uint32_t count = expr->depth - call.base;
    if (count > body->program->arity) return ta_error(reader, "argument count exceeds image frame width");
    uint32_t kept = count;
    if (!ta_argument_locals(reader, body, kept)) return false;
    for (uint32_t i = count; i > 0; --i) {
        uint8_t type = expr->types[call.base + i - 1];
        if (i <= kept) {
            ta_box_value(body, type);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        } else if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    }
    if (!ta_address_definition(body->program, call.function)) body->writer.failed = true;
    ta_box_value(body, TA_VOID);
    if (call.targets.first) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, call.saved_slot);
    else ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + call.function);
    ta_box_value(body, TA_FUNCTION);
    for (uint32_t i = 0; i < body->program->arity; ++i) {
        if (i < kept) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        else ta_box_value(body, TA_VOID);
    }
    ta_integer(&body->writer, count);
    ta_call_definition(body, TA_CALL_DISPATCH);
    expr->depth = call.base;
    expr->types[expr->depth++] = TA_DYNAMIC;
    return true;
}

/* A finite, immutable target set lets both arms use their ordinary entry
 * points. Spill complex argument expressions once before selecting an arm. */
static bool ta_selected_call(ta_body *body, const ta_operator *call)
{
    uint32_t first = call->targets.first - 1u, second = call->targets.second - 1u;
    if (first == second) {
        ta_call_scalar(body, first, call->code_start);
        return true;
    }
    const ta_function *fn = &body->program->functions[first];
    ta_arguments args = {.count = fn->parameter_count};
    ta_buffer *code = body->writer.output;
    if (ta_local_arguments((ta_bytes){code->data + call->code_start, code->length - call->code_start}, &args)) {
        code->length = call->code_start;
    } else {
        ta_function *caller = body->function;
        if (args.count > TA_MAX_LOCALS - caller->parameter_count - caller->local_count) return false;
        for (uint32_t i = args.count; i > 0; --i) {
            uint32_t slot = caller->parameter_count + caller->local_count;
            caller->local_types[caller->local_count++] = fn->parameter_types[i - 1];
            args.slots[i - 1] = slot;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
        }
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, call->saved_slot);
    ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + first);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, ta_wasm_type(fn->result_type));
    for (unsigned arm = 0; arm < 2; ++arm) {
        if (arm) ta_write_byte(&body->writer, TA_OP_ELSE);
        size_t start = code->length;
        for (uint32_t i = 0; i < args.count; ++i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, args.slots[i]);
        ta_call_scalar(body, arm ? second : first, start);
    }
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

/* Copy evaluated parameters into fresh slots. Writes to captured parameters
 * address the environment slots directly, including across early returns. */
static bool ta_private_call(ta_body *body, ta_expression *expr, ta_operator call)
{
    const ta_private_worker *worker = body->program->workers[call.function];
    const ta_function *fn = &worker->code;
    uint32_t count = expr->depth - call.base;
    ta_function *caller = body->function;
    uint32_t first = caller->parameter_count + caller->local_count;
    if (count != worker->arguments || count + fn->local_count > TA_MAX_LOCALS - first) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (expr->types[call.base + i] != TA_NUMBER) return false;
    ta_arguments args = {.count = count};
    ta_buffer *output = body->writer.output;
    bool locals = ta_inline_branch_body(fn, count) && ta_local_arguments(
        (ta_bytes){output->data + call.code_start, output->length - call.code_start}, &args);
    if (locals) output->length = call.code_start;
    else {
        for (uint32_t i = 0; i < count; ++i) {
            args.slots[i] = first + i;
            caller->local_types[caller->local_count++] = TA_NUMBER;
        }
        for (uint32_t i = count; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, first + i - 1);
        first += count;
    }
    args.count = fn->parameter_count;
    for (uint32_t i = 0; i < worker->captures; ++i) args.slots[count + i] = call.saved_slot + i;
    for (uint32_t i = 0; i < fn->local_count; ++i) caller->local_types[caller->local_count++] = fn->local_types[i];
    ta_copy_inline_body(&body->writer, fn, (ta_inline_frame){&args, first, ta_inline_branch_body(fn, 0) == TA_RETURN_BLOCK});
    expr->depth = call.base;
    expr->types[expr->depth++] = fn->result_type;
    return true;
}

/* Generic frames consume at most the image's positional width. Ordinary
 * data properties beyond it have no observable read effects. */
static bool ta_apply_callback(ta_reader *reader, ta_body *body, bool construct, uint32_t argc)
{
    if (!ta_argument_locals(reader, body, 3)) return false;
    const uint16_t *slots = body->argument_slots;
    for (unsigned i = 3; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    uint32_t receiver = construct ? (argc >= 3 ? slots[2] : slots[0]) : slots[1];
    uint32_t list = construct ? slots[1] : slots[2];
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_call_intrinsic(body, construct ? TA_INTRINSIC_REQUIRE_CONSTRUCTOR : TA_INTRINSIC_DISPATCH_SLOT);
    ta_write_byte(&body->writer, TA_OP_DROP);
    if (construct && argc >= 3) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
        ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_CONSTRUCTOR);
        ta_write_byte(&body->writer, TA_OP_DROP);
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, list);
    ta_integer(&body->writer, body->program->arity);
    ta_call_intrinsic(body, TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH);
    uint32_t length = ta_scratch_slot(body, TA_BOOLEAN);
    if (length == UINT32_MAX) return ta_error(reader, "argument list exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, length);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    for (uint32_t i = 0; i < body->program->arity; ++i) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, length);
        ta_integer(&body->writer, i);
        ta_write_byte(&body->writer, TA_OP_I32_GT_S);
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_write_byte(&body->writer, TA_I64);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, list);
        ta_number_constant(&body->writer, i);
        ta_box_value(body, TA_NUMBER);
        ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
        ta_write_byte(&body->writer, TA_OP_ELSE);
        ta_box_value(body, TA_VOID);
        ta_write_byte(&body->writer, TA_OP_END);
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, length);
    ta_call_definition(body, construct ? UINT32_MAX : TA_CALL_DISPATCH);
    return true;
}

/* Whether the argument list that starts at the reader's position, after its "(",
 * has a spread argument. */
bool ta_spread_arguments(const ta_reader *reader)
{
    uint32_t depth = 0;
    for (uint32_t i = reader->position; i < reader->source->count; ++i) {
        ta_token token = reader->source->tokens[i];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) return false;
            --depth;
        } else if (!depth && ta_is(token, "...")) return true;
    }
    return false;
}

/* A generic call or new whose arguments spread (ECMA-262 13.3.8.1): its callee and
 * receiver, or its target, then an array that the arguments fill as an array
 * literal's elements; the closing parenthesis calls as Reflect.apply or
 * Reflect.construct does. */
bool ta_spread_call(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_operator *marker = &expression->operators[expression->count - 1];
    bool construct = marker->kind == TA_CONSTRUCT_CALL;
    if (construct) ta_write_byte(&body->writer, TA_OP_DROP); /* The target is its own newTarget. */
    else if (marker->bare_call) ta_box_value(body, TA_VOID);
    else { /* [receiver, callee] to [callee, receiver] */
        uint32_t callee = ta_frame_local(body->function, TA_DYNAMIC), receiver = ta_frame_local(body->function, TA_DYNAMIC);
        if (receiver == UINT32_MAX) return ta_error(reader, "call exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, callee);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    }
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    *marker = (ta_operator){.kind = TA_ARRAY_LITERAL, .base = marker->base,
        .function = construct ? TA_SPREAD_CONSTRUCT_LIST : TA_SPREAD_ARGUMENT_LIST};
    expression->wants_operand = true;
    return true;
}

static bool ta_close_spread_call(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_operator marker = expression->operators[expression->count - 1];
    if (!expression->wants_operand) {
        if (expression->depth != marker.base + 1) return ta_error(reader, "invalid argument");
        ta_box_value(body, expression->types[--expression->depth]);
        if (marker.opcode) {
            if (!ta_spread_elements(reader, body)) return false;
        } else ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
    } else if (marker.opcode) return ta_error(reader, "expected a spread value");
    ta_box_value(body, TA_ARRAY);
    bool construct = marker.function == TA_SPREAD_CONSTRUCT_LIST;
    if (construct) ta_box_value(body, TA_VOID); /* Reflect.construct's third operand, absent. */
    if (!ta_apply_callback(reader, body, construct, construct ? 2 : 3)) return false;
    --expression->count;
    expression->types[expression->depth++] = TA_DYNAMIC;
    expression->wants_operand = false;
    ++reader->position;
    return true;
}

/* The callee of the call whose ")" is at the reader: the name before its "(" (a function's, a
 * method's, a constructor's), where a call that throws says it was. False for a group or a callee
 * that is itself an expression. */
static bool ta_callee(const ta_reader *reader, ta_reader *callee)
{
    const ta_tokens *source = reader->source;
    if (reader->position >= source->count || !ta_is(source->tokens[reader->position], ")")) return false;
    uint32_t depth = 0, index = reader->position + 1;
    while (index-- > 0) {
        if (ta_is(source->tokens[index], ")")) ++depth;
        else if (ta_is(source->tokens[index], "(") && --depth == 0) break;
    }
    if (index == UINT32_MAX || index == 0) return false;
    const ta_token *name = &source->tokens[index - 1];
    bool member = index >= 2 && (ta_is(source->tokens[index - 2], ".") || ta_is(source->tokens[index - 2], "?."));
    if (!name->identifier && !member) return false;
    *callee = *reader;
    callee->position = index;
    return true;
}

static bool ta_close_operators(ta_reader *reader, ta_body *body, ta_expression *expression);

/* A call's throw sites are its callee's (ta_callee). */
bool ta_close_expression(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    const ta_reader *outer = body->reader;
    ta_reader callee;
    if (outer == reader && ta_callee(reader, &callee)) body->reader = &callee;
    bool closed = ta_close_operators(reader, body, expression);
    body->reader = outer;
    return closed;
}

static bool ta_close_operators(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (!ta_flush(reader, body, expression)) return false;
    if (expression->count == 0) return ta_error(reader, "unbalanced expression");
    ta_operator marker = expression->operators[expression->count - 1];
    if (marker.kind == TA_FUNCTION_CALL && !expression->wants_operand) ta_call_argument(body, expression, &marker);
    if (marker.kind == TA_ARRAY_LITERAL && marker.function) return ta_close_spread_call(reader, body, expression);
    if (marker.kind == TA_ARRAY_LITERAL || marker.kind == TA_ARRAY_INDEX) return ta_error(reader, "expected closing bracket");
    if (marker.kind == TA_CONSEQUENT) return ta_early_error(reader, "conditional needs an alternate");
    if (marker.kind == TA_MATH_CALL && !expression->wants_operand) {
        if (!ta_math_argument(reader, body, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if ((marker.kind == TA_CONVERSION_CALL || marker.kind == TA_REGEX_CALL) && !expression->wants_operand) {
        if (!ta_conversion_argument(reader, &body->writer, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if (marker.kind == TA_NUMBER_CALL && !expression->wants_operand &&
        !ta_number_argument(reader, body, expression)) return false;
    if ((marker.kind == TA_COLLECTION_CALL || marker.kind == TA_COLLECTION_CONSTRUCTOR) && !expression->wants_operand) {
        if (!ta_collection_argument(reader, body, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if (marker.kind == TA_OBJECT_CALL || marker.kind == TA_METHOD_CALL || marker.kind == TA_BUILTIN_CALL || marker.kind == TA_CONSTRUCT_CALL || marker.kind == TA_VISITOR_CALL || marker.kind == TA_CONCAT_CALL || marker.kind == TA_APPLY_CALL) {
        if (!expression->wants_operand && !ta_object_argument(reader, body, expression)) return false;
        unsigned argc = marker.commas + (expression->wants_operand ? 0u : 1u);
        unsigned actual = argc;
        if (marker.kind == TA_METHOD_CALL && marker.opcode > body->program->arity)
            actual -= 2; /* The library's invokeCallback supplies receiver and callee explicitly. */
        if ((marker.kind == TA_METHOD_CALL || marker.kind == TA_BUILTIN_CALL || marker.kind == TA_CONSTRUCT_CALL || marker.kind == TA_VISITOR_CALL || marker.kind == TA_CONCAT_CALL) &&
            actual > body->program->arity) return ta_error(reader, "argument count exceeds image frame width");
        bool unary_call = marker.bare_call && argc == 1;
        if (marker.bare_call && !unary_call) {
            /* The strict receiver precedes the already evaluated callee and arguments. */
            if (!ta_argument_locals(reader, body, argc + 1)) return false;
            for (unsigned i = argc + 1; i > 0; --i)
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
            ta_box_value(body, TA_VOID);
            for (unsigned i = 0; i <= argc; ++i)
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        }
        if (!unary_call && marker.kind != TA_BUILTIN_CALL)
            for (unsigned i = argc; i < marker.opcode; ++i) ta_box_value(body, TA_VOID);
        /* A guarded static call (d-patched-builtins): the arguments wait in locals while the guard
         * picks the lowered arm or a generic call of the live property. */
        uint16_t spilled[4];
        unsigned passed = argc < marker.opcode ? argc : marker.opcode;
        if (marker.static_guard) {
            if (marker.opcode > sizeof spilled || passed > body->program->arity)
                return ta_error(reader, "argument count exceeds image frame width");
            if (!ta_argument_locals(reader, body, marker.opcode)) return false;
            for (unsigned i = 0; i < marker.opcode; ++i) spilled[i] = body->argument_slots[i];
            for (unsigned i = marker.opcode; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, spilled[i - 1]);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, marker.static_guard - 1);
            ta_write_byte(&body->writer, TA_OP_IF);
            ta_write_byte(&body->writer, TA_I64);
            ++body->labels;
            for (unsigned i = 0; i < marker.opcode; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, spilled[i]);
        }
        /* A program's JSON call names how many arguments it wrote, so a replaced member gets them as
         * written (d-patched-builtins). */
        if (marker.kind == TA_OBJECT_CALL && argc > 1) {
            uint8_t written = (uint8_t)marker.function;
            if (written == TA_INTRINSIC_JSON_PARSE) written = TA_INTRINSIC_JSON_PARSE_TWO;
            else if (written == TA_INTRINSIC_JSON_STRINGIFY)
                written = argc > 2 ? TA_INTRINSIC_JSON_STRINGIFY_THREE : TA_INTRINSIC_JSON_STRINGIFY_TWO;
            marker.function = (marker.function & ~0xffu) | written;
        }
        if (unary_call) {
            ta_call_intrinsic(body, TA_INTRINSIC_CALL_UNARY);
        } else if (marker.kind == TA_APPLY_CALL) {
            if (!ta_apply_callback(reader, body, marker.function != 0, argc)) return false;
        } else if (marker.kind == TA_BUILTIN_CALL) {
            marker.commas = (uint8_t)argc;
            if (!ta_call_checked_builtin(reader, body, marker)) return false;
        } else if (marker.kind == TA_CONCAT_CALL) {
            if (!ta_call_concat(reader, body, argc)) return false;
        } else if (marker.kind == TA_VISITOR_CALL) {
            if (!ta_call_visitor(reader, body, marker, argc)) return false;
        } else if (marker.kind == TA_OBJECT_CALL && (marker.function & (TA_JSON_GUEST | TA_JSON_FALLBACK))) {
            if (!ta_call_json(reader, body, marker)) return false;
        } else if (marker.kind == TA_METHOD_CALL || marker.kind == TA_CONSTRUCT_CALL) {
            ta_integer(&body->writer, actual);
            ta_call_definition(body, marker.kind == TA_CONSTRUCT_CALL ? UINT32_MAX : TA_CALL_DISPATCH);
            if (marker.kind == TA_CONSTRUCT_CALL && marker.has_object) {
                ta_call_intrinsic(body, TA_INTRINSIC_BIND_SUPER);
                const ta_lexical *scope = ta_nonarrow_scope(body);
                if (scope && !ta_initialize_fields(reader, body, scope->fields, true)) return false;
            }
        } else {
            if (marker.function == TA_INTRINSIC_OBJECT_CREATE && argc >= 2) body->program->needs_descriptors = true;
            ta_call_intrinsic(body, (uint8_t)marker.function);
        }
        if (marker.static_guard) {
            ta_box_value(body, marker.value_type);
            ta_static_fallback(body, (ta_static_arguments){spilled, passed, marker.static_guard});
            marker.value_type = TA_DYNAMIC;
        }
        expression->types[expression->depth++] = marker.value_type;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_REDUCER_CALL) {
        if (expression->depth != marker.base + 3) return ta_error(reader, "invalid private reducer call");
        const ta_function *fn = &body->program->functions[marker.function];
        ta_arguments args = {.count = 3};
        ta_buffer *code = body->writer.output;
        if (ta_local_arguments((ta_bytes){code->data + marker.code_start, code->length - marker.code_start}, &args)) {
            code->length = marker.code_start;
            for (uint32_t i = 0; i < fn->parameter_count; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, args.slots[i]);
        } else {
            for (uint32_t i = 3; i > fn->parameter_count; --i) ta_write_byte(&body->writer, TA_OP_DROP);
        }
        ta_call_scalar(body, marker.function, marker.code_start);
        expression->depth = marker.base;
        expression->types[expression->depth++] = TA_NUMBER;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_PRIVATE_CALL) {
        if (!ta_private_call(body, expression, marker)) {
            body->retry_private = true;
            return false;
        }
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_RECEIVER_CALL) {
        if (!expression->wants_operand && !ta_ignored_argument(reader, body, expression)) return false;
        if (marker.function == TA_INTRINSIC_ITER_MAKE) ta_integer(&body->writer, marker.opcode);
        if (marker.function) ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[expression->depth++] = marker.value_type;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_ARRAY_CALL) {
        if (!ta_finish_array_call(reader, body, expression)) return false;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    --expression->count;
    if (marker.kind == TA_GROUP) {
        if (expression->wants_operand || expression->depth != marker.base + 1)
            return ta_error(reader, "parentheses must hold one expression");
    } else if (marker.kind == TA_COLLECTION_CONSTRUCTOR) {
        if (marker.opcode == TA_ITER_OPTIONAL) {
            if (!ta_collect_iterable(reader, body, marker.value_type)) return false;
        } else ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[expression->depth++] = marker.value_type;
    } else if (marker.kind == TA_COLLECTION_CALL) {
        int needed = ta_collection_arity(marker.function);
        if (needed >= 0) {
            unsigned supplied = marker.commas + (expression->wants_operand ? 0u : 1u);
            while (supplied++ < (unsigned)needed) ta_box_value(body, TA_VOID);
        } else if (expression->wants_operand && marker.commas == 0 && marker.function != TA_INTRINSIC_SET_CLEAR) {
            ta_number_constant(&body->writer, 0);
            ta_integer(&body->writer, TA_VOID);
        }
        ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[marker.base - 1] = marker.value_type;
    } else if (marker.kind == TA_REGEX_CALL) {
        if (marker.value_type != TA_STRING) {
            ta_box_value(body, marker.value_type ? marker.value_type : TA_VOID);
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_COERCE);
        }
        if (!ta_emit_matcher(reader, body, marker.matcher, false)) return false;
        expression->types[expression->depth++] = TA_BOOLEAN;
    } else if (marker.kind == TA_CONVERSION_CALL) {
        if (!ta_convert_value(reader, body, &marker)) return false;
        expression->types[expression->depth++] = (uint8_t)marker.function;
    } else if (marker.kind == TA_NUMBER_CALL) {
        if (expression->wants_operand && marker.commas == 0) ta_integer(&body->writer, 0);
        expression->types[expression->depth++] = TA_BOOLEAN;
    } else if (marker.kind == TA_MATH_CALL) {
        unsigned argc = marker.commas + (expression->wants_operand ? 0u : 1u);
        if (!ta_finish_math(reader, body, &marker, argc)) return false;
        expression->types[expression->depth++] = TA_NUMBER;
    } else {
        const ta_function *function = &body->program->functions[marker.function];
        uint32_t count = expression->depth - marker.base;
        if (count != marker.commas + (expression->wants_operand ? 0u : 1u))
            return ta_error(reader, "invalid function arguments");
        bool specialized = count == function->parameter_count && ta_plain_parameters(function);
        for (uint32_t i = 0; specialized && i < count; ++i)
            specialized = function->parameter_types[i] == expression->types[marker.base + i];
        if (specialized && marker.targets.first) specialized = ta_selected_call(body, &marker);
        /* Another body whose result is still being inferred (mutual
         * recursion) may settle on any representation: call its general
         * entry, which returns a tagged value whatever it settles on. */
        if (specialized && function->infer_result && function->code.data == NULL && marker.function != body->owner)
            specialized = false;
        if (!specialized) {
            if (!ta_general_arguments(reader, body, expression)) return false;
            expression->wants_operand = false;
            ++reader->position;
            return true;
        }
        expression->depth = marker.base;
        expression->types[expression->depth++] = function->result_type;
        if (function->infer_result && function->code.data == NULL) {
            uint8_t assumed = body->program->assumed_results[marker.function];
            if (assumed != 0 && assumed != function->result_type) {
                /* A return changed the representation an earlier recursive
                 * call took: compile the body again with tagged results. */
                if (marker.function != body->owner)
                    return ta_error(reader, "recursive returns require a consistent representation");
                body->widen_result = true;
                return false;
            }
            if (!ta_assume_result(body->program, marker.function, function->result_type))
                return ta_error(reader, "call exceeds compilation workspace");
        }
        if (!marker.targets.first) ta_call_scalar(body, marker.function, marker.code_start);
    }
    expression->wants_operand = false;
    ++reader->position;
    return true;
}
