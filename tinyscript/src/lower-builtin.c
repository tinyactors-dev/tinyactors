/* Lowering of built-in calls: built-in reads, Math, Number and collection arguments, method
 * dispatch and visitors. */
#include "compiler-internal.h"

/* The second argument of a JSON call, read from the tokens after its parenthesis. A reviver, or a
 * replacer that is not null, undefined or an array literal, calls the guest body directly; any other
 * JSON.stringify calls it when the native serializer returns null (d-json-guest). JSON.parse without
 * a reviver links nothing (d-library-bodies). */
uint32_t ta_json_route(const ta_tokens *source, uint32_t position, bool stringify)
{
    const ta_token *tokens = source->tokens;
    uint32_t count = source->count, at = position, start = 0, depth = 0;
    for (; at < count; ++at) {
        ta_token token = tokens[at];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        } else if (!depth && ta_is(token, ",")) {
            if (start) break;
            start = at + 1;
        }
    }
    if (!start || start >= at) return stringify ? TA_JSON_FALLBACK : 0;
    if (at - start == 1 && (ta_is(tokens[start], "null") || ta_is(tokens[start], "undefined")))
        return stringify ? TA_JSON_FALLBACK : 0;
    if (!stringify) return TA_JSON_GUEST;
    if (ta_is(tokens[start], "[") && ta_is(tokens[at - 1], "]")) {
        uint32_t nesting = 0, close = start;
        for (; close < at; ++close) {
            if (ta_is(tokens[close], "(") || ta_is(tokens[close], "[") || ta_is(tokens[close], "{")) ++nesting;
            else if ((ta_is(tokens[close], ")") || ta_is(tokens[close], "]") || ta_is(tokens[close], "}")) && --nesting == 0) break;
        }
        if (close == at - 1) return TA_JSON_FALLBACK;
    }
    return TA_JSON_GUEST;
}

/* Whether ta_read_builtin lowers what starts at the reader's position: a static function's
 * member (JSON.parse and JSON.stringify among them), Reflect.construct (a call, or a value it
 * refuses), Reflect.apply( and Reflect.ownKeys(. Any other use of the name reads the global binding. */
bool ta_lowered_builtin(const ta_reader *reader)
{
    const ta_token *tokens = reader->source->tokens + reader->position;
    size_t left = reader->source->count - reader->position;
    if (left < 3 || !ta_is(tokens[1], ".")) return false;
    for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i)
        if (ta_is(tokens[0], ta_static_functions[i].owner) && ta_is(tokens[2], ta_static_functions[i].member)) return true;
    /* Reflect.construct as a value is refused by name: its call needs a construct path of its own. */
    if (ta_is(tokens[0], "Reflect") && ta_is(tokens[2], "construct")) return true;
    if (left < 4 || !ta_is(tokens[3], "(")) return false;
    if (ta_is(tokens[0], "Reflect"))
        return ta_is(tokens[2], "apply") || ta_is(tokens[2], "construct") || ta_is(tokens[2], "ownKeys");
    return ta_is(tokens[0], "Date") && ta_is(tokens[2], "now");
}

/* The live value of Owner.member at the reader's position, read as a generic member read reads it
 * (the owner through its binding, then its property), with the owner kept in a local when receiver
 * is not zero (d-patched-builtins). */
static bool ta_live_member(ta_reader *reader, ta_body *body, uint32_t receiver)
{
    ta_tokens owner = *reader->source;
    owner.count = reader->position + 1;
    ta_reader at = *reader;
    at.source = &owner;
    uint8_t type = ta_compile_expression(&at, body);
    if (!type) return false;
    ta_box_value(body, type);
    if (receiver) ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, receiver);
    if (!ta_emit_string(reader, body, reader->source->tokens[reader->position + 2])) return false;
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    return true;
}

/* Whether a read of the static function ta_static_functions[index] is guarded: Date's, JSON's and
 * Reflect's members, outside the library and the original-intrinsics kernels, whose bodies are
 * guarded whole. */
static bool ta_guarded_static(const ta_body *body, size_t index)
{
    const char *owner = ta_static_functions[index].owner;
    return !body->library && !body->original_intrinsics &&
        (ta_equal(ta_text(owner), ta_text("Date")) || ta_equal(ta_text(owner), ta_text("JSON")) ||
         ta_equal(ta_text(owner), ta_text("Reflect")));
}

/* A lowered static call keeps its intrinsic only while its owner's live property is the original
 * native (d-patched-builtins). The guard runs where the member is read, before the arguments: it
 * sets an i32 local and, when it fails, reads the owner and its property into the two i64 locals
 * after it, so a patched call reads its callee in the order a generic call does. Returns the
 * guard local + 1, 0 for an unguarded read, UINT32_MAX after an error. */
static uint32_t ta_static_guard(ta_reader *reader, ta_body *body, size_t index)
{
    if (!ta_guarded_static(body, index)) return 0;
    ta_function *fn = body->function;
    uint32_t guard = fn->parameter_count + fn->local_count;
    if (guard + 3 > TA_MAX_LOCALS) {
        ta_error(reader, "a guarded built-in call exceeds the local limit");
        return UINT32_MAX;
    }
    fn->local_types[fn->local_count++] = TA_BOOLEAN;
    fn->local_types[fn->local_count++] = TA_DYNAMIC;
    fn->local_types[fn->local_count++] = TA_DYNAMIC;
    ta_integer(&body->writer, (uint32_t)index);
    ta_call_intrinsic(body, TA_INTRINSIC_STATIC_ORIGINAL);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, guard);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    ta_box_value(body, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    if (!ta_live_member(reader, body, guard + 1)) return UINT32_MAX;
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, guard + 2);
    return guard + 1;
}

/* The patched arm of a guarded static call, after its lowered arm: the live callee called with the
 * live owner as its receiver and the spilled arguments, as a generic call is. Closes the guard's if. */
void ta_static_fallback(ta_body *body, ta_static_arguments arguments)
{
    uint32_t guard = arguments.guard - 1;
    ta_write_byte(&body->writer, TA_OP_ELSE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, guard + 1);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, guard + 2);
    for (uint32_t i = 0; i < arguments.count; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, arguments.slots[i]);
    for (uint32_t i = arguments.count; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, arguments.count);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
}

bool ta_read_builtin(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_token builtin = ta_peek(reader);
    size_t lowered_index = 0;
    if (reader->position + 2 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ".")) {
        ta_token member = reader->source->tokens[reader->position + 2];
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
            if (!ta_is(builtin, ta_static_functions[i].owner) || !ta_is(member, ta_static_functions[i].member)) continue;
            for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k) /* Array.from, Object.groupBy */
                if (ta_is(member, ta_wide_visitor_names[k])) {
                    body->program->extended_visitors = true;
                    body->program->wide_named |= UINT64_C(1) << k;
                }
            /* Date.now( lowers to the clock intrinsic, Reflect.apply( to the apply call and JSON.parse( and
             * JSON.stringify( to the JSON intrinsics; read as values they are their natives. */
            bool json = ta_is(builtin, "JSON") && (ta_is(member, "parse") || ta_is(member, "stringify"));
            bool lowered = ta_static_functions[i].direct_lowering || (ta_is(builtin, "Date") && ta_is(member, "now")) ||
                (ta_is(builtin, "Reflect") && ta_is(member, "apply")) || json;
            if (lowered && !ta_pending_construct(expression) && reader->position + 3 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 3], "(")) {
                lowered_index = i;
                break;
            }
            /* A JSON native read as a value links its guest half (a reviver, a replacer, a toJSON) into the
             * wider visitor, where the native routes such a call; the visitor names it by its method. */
            for (unsigned k = 0; json && k < TA_WIDE_VISITOR_NAMES; ++k)
                if (ta_equal(ta_text(ta_wide_visitor_names[k]), ta_text(ta_is(member, "parse") ? "jsonParse" : "jsonStringify"))) {
                    body->program->extended_visitors = true;
                    body->program->wide_named |= UINT64_C(1) << k;
                }
            /* Read as a value, the member is the original native only while its owner's live property
             * is (d-patched-builtins); otherwise it is that property. */
            bool guarded = ta_guarded_static(body, i);
            if (guarded) {
                ta_integer(&body->writer, (uint32_t)i);
                ta_call_intrinsic(body, TA_INTRINSIC_STATIC_ORIGINAL);
                ta_write_byte(&body->writer, TA_OP_IF);
                ta_write_byte(&body->writer, TA_I64);
                ++body->labels;
            }
            ta_token path = {.kind = TA_WORD, .text = ta_text(ta_static_functions[i].path)};
            if (!ta_emit_string(reader, body, path)) return false;
            ta_call_intrinsic(body, TA_INTRINSIC_BUILTIN_FUNCTION);
            if (guarded) {
                ta_write_byte(&body->writer, TA_OP_ELSE);
                if (!ta_live_member(reader, body, 0)) return false;
                ta_write_byte(&body->writer, TA_OP_END);
                --body->labels;
            }
            reader->position += 3;
            expression->types[expression->depth++] = TA_DYNAMIC;
            expression->wants_operand = false;
            return true;
        }
    }
    /* A program's JSON call that reaches the intrinsic reads the live member there (interpreter.c);
     * one whose reviver or replacer calls the guest body directly is guarded here, as Date.now() and
     * Reflect.apply( are (d-patched-builtins). */
    bool json_call = ta_is(builtin, "JSON");
    uint32_t guard = 0;
    if (lowered_index && (!json_call || (!body->library &&
        (ta_json_route(reader->source, reader->position + 4, ta_is(reader->source->tokens[reader->position + 2], "stringify")) & TA_JSON_GUEST))))
        guard = ta_static_guard(reader, body, lowered_index);
    if (guard == UINT32_MAX) return false;
    if (ta_take(reader, "JSON")) {
        if (!ta_expect(reader, ".")) return false;
        bool stringify = ta_take(reader, "stringify");
        if (!stringify && !ta_expect(reader, "parse")) return false;
        if (!ta_expect(reader, "(")) return false; /* Read as a value, either is a static function (above). */
        uint32_t route = body->library ? 0 : ta_json_route(reader->source, reader->position, stringify);
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_OBJECT_CALL, .base = expression->depth,
            .function = (body->library ? (stringify ? TA_INTRINSIC_JSON_STRINGIFY_LIBRARY : TA_INTRINSIC_JSON_PARSE_LIBRARY) :
                stringify ? TA_INTRINSIC_JSON_STRINGIFY : TA_INTRINSIC_JSON_PARSE) | route, .opcode = stringify ? 3 : 2,
            .value_type = TA_DYNAMIC, .static_guard = guard};
        return true;
    }
    bool reflect = ta_take(reader, "Reflect");
    if (reflect || ta_take(reader, "Object")) {
        if (!reflect && ta_is(ta_peek(reader), "(")) return ta_object_conversion(reader, body, expression, TA_BOX_TO_OBJECT);
        if (!ta_expect(reader, ".")) return false;
        if (!reflect && ta_take(reader, "prototype")) {
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_ROOT);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        uint8_t method, arity = 2, result = TA_DYNAMIC;
        if (reflect && (ta_is(ta_peek(reader), "apply") || ta_is(ta_peek(reader), "construct"))) {
            bool construct = ta_take(reader, "construct");
            if (!construct) ++reader->position;
            if (construct && !ta_is(ta_peek(reader), "(")) {
                --reader->position;
                return ta_error(reader, "Reflect.construct as a value waits for the library image (d-effect-natives)");
            }
            if (!ta_expect(reader, "(")) return false;
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_APPLY_CALL, .base = expression->depth, .opcode = 3, .function = construct, .value_type = TA_DYNAMIC,
                .static_guard = construct ? 0 : guard};
            return true;
        }
        if (reflect) {
            if (!ta_expect(reader, "ownKeys")) return false;
            method = TA_INTRINSIC_REFLECT_KEYS; arity = 1; result = TA_ARRAY;
        } else if (ta_take(reader, "keys")) { method = TA_INTRINSIC_OBJECT_KEYS; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "values")) { method = TA_INTRINSIC_OBJECT_VALUES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "entries")) { method = TA_INTRINSIC_OBJECT_ENTRIES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "getOwnPropertyNames")) { method = TA_INTRINSIC_OBJECT_NAMES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "getOwnPropertySymbols")) { method = TA_INTRINSIC_OBJECT_SYMBOLS; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "create")) { method = TA_INTRINSIC_OBJECT_CREATE; result = TA_RECORD; }
        else if (ta_take(reader, "getPrototypeOf")) { method = TA_INTRINSIC_OBJECT_PROTOTYPE; arity = 1; }
        else if (ta_take(reader, "setPrototypeOf")) method = TA_INTRINSIC_OBJECT_SET_PROTOTYPE;
        else return ta_error(reader, "unsupported Object member");
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_OBJECT_CALL, .base = expression->depth, .function = method, .opcode = arity, .value_type = result};
        return true;
    }
    if (ta_is(builtin, "Number") || ta_is(builtin, "BigInt") || ta_is(builtin, "Boolean") || ta_is(builtin, "String")) {
        ++reader->position;
        if (ta_is(builtin, "String") && ta_take(reader, ".")) {
            if (!ta_expect(reader, "prototype")) return false;
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_PROTOTYPE);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        if (ta_is(builtin, "Number") && ta_is(ta_peek(reader), ".")) return ta_number_member(reader, body, expression);
        if (ta_is(builtin, "BigInt") && ta_take(reader, ".")) {
            if (ta_take(reader, "prototype")) {
                ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_PROTOTYPE);
                expression->types[expression->depth++] = TA_RECORD;
                expression->wants_operand = false;
                return true;
            }
            uint8_t method = TA_INTRINSIC_BIGINT_AS_INT_N;
            if (ta_take(reader, "asUintN")) method = TA_INTRINSIC_BIGINT_AS_UINT_N;
            else if (!ta_expect(reader, "asIntN")) return false;
            if (!ta_expect(reader, "(")) return false;
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_OBJECT_CALL, .base = expression->depth, .function = method, .opcode = 2, .value_type = TA_BIGINT};
            return true;
        }
        if (!ta_expect(reader, "(")) return false;
        uint8_t target = ta_is(builtin, "Number") ? TA_NUMBER : ta_is(builtin, "Boolean") ? TA_BOOLEAN : ta_is(builtin, "String") ? TA_STRING : TA_BIGINT;
        ta_token literal = ta_peek(reader);
        if (target == TA_NUMBER && literal.kind == TA_LITERAL_STRING &&
            reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ")")) {
            ta_buffer data = body->program->data;
            size_t start = data.length;
            if (!ta_string_decode(literal.text, &data)) return ta_error(reader, "invalid string or literal workspace exhausted");
            ta_bytes units = {data.data + start, data.length - start};
            double value;
            if (!ta_parse_number(units, TA_NUMBER_STRING, &value)) value = ta_binary64_nan();
            ta_number_constant(&body->writer, value);
            reader->position += 2;
            expression->types[expression->depth++] = TA_NUMBER;
            expression->wants_operand = false;
            return true;
        }
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_CONVERSION_CALL, .base = expression->depth, .function = target};
        return true;
    }
    if (!ta_expect(reader, "Date") || !ta_expect(reader, ".") || !ta_expect(reader, "now") ||
        !ta_expect(reader, "(") || !ta_expect(reader, ")")) return false;
    if (guard) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, guard - 1);
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_write_byte(&body->writer, TA_I64);
        ++body->labels;
    }
    ta_call_intrinsic(body, TA_INTRINSIC_CLOCK_NOW);
    if (guard) {
        ta_box_value(body, TA_NUMBER);
        ta_static_fallback(body, (ta_static_arguments){.guard = guard});
    }
    expression->types[expression->depth++] = guard ? TA_DYNAMIC : TA_NUMBER;
    expression->wants_operand = false;
    return true;
}

/* The same lowering handles an eager immutable operand and a reference
 * converted after all argument expressions have run. Word methods consume
 * ToUint32 operands and apply the operation once the last word is present. */
static void ta_lower_math_operand(ta_body *body, uint8_t kind, uint8_t opcode, bool prior)
{
    if (kind == TA_MATH_WORD) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
    else if (kind == TA_MATH_UNARY || prior) {
        ta_write_byte(&body->writer, opcode);
        if (opcode == TA_OP_F32_DEMOTE_F64) ta_write_byte(&body->writer, TA_OP_F64_PROMOTE_F32);
    }
}

/* A prefix of immutable primitives can fold directly on the operand stack.
 * A reference can change while a later argument runs. Keep it and the
 * remaining operands until all argument expressions have finished. */
bool ta_math_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected a Math argument");
    uint8_t input = expr->types[--expr->depth];
    uint8_t kind = ta_math_methods[call->function].kind;
    uint8_t opcode = ta_math_methods[call->function].opcode;
    if (kind == TA_MATH_HOST || (kind == TA_MATH_UNARY && call->commas) ||
        (kind == TA_MATH_WORD && call->commas >= (opcode == TA_OP_I32_MUL ? 2u : 1u))) {
        if (input != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
        return true;
    }
    if (call->saved_slot || (input != TA_NUMBER && input != TA_BOOLEAN &&
            input != TA_NULL && input != TA_VOID && input != TA_STRING)) {
        ta_box_value(body, input);
        ++call->saved_slot; /* Number of deferred operands on the stack. */
        return true;
    }
    if (input == TA_BOOLEAN || input == TA_NULL) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
    else if (input == TA_VOID) ta_number_constant(&body->writer, ta_binary64_nan());
    else if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
    ta_lower_math_operand(body, kind, opcode, call->commas != 0);
    return true;
}

/* Whether a collection member lowers to its intrinsic; any other member is read and called as a property. */
bool ta_builtin_member_known(uint8_t receiver, ta_token member)
{
    for (size_t i = 0; i < sizeof ta_builtin_members / sizeof ta_builtin_members[0]; ++i)
        if (ta_builtin_members[i].owner == receiver && ta_is(member, ta_builtin_members[i].name)) return true;
    return false;
}

bool ta_builtin_member(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    uint8_t receiver = expression->types[expression->depth - 1];
    size_t i = 0, count = sizeof ta_builtin_members / sizeof ta_builtin_members[0];
    while (i < count && (ta_builtin_members[i].owner != receiver ||
                         !ta_is(ta_peek(reader), ta_builtin_members[i].name))) ++i;
    if (i == count) return ta_error(reader, "unsupported built-in member");
    ++reader->position;
    uint8_t method = ta_builtin_members[i].intrinsic, result = ta_builtin_members[i].result;
    if (method == TA_INTRINSIC_MAP_SIZE || method == TA_INTRINSIC_SET_SIZE) {
        ta_call_intrinsic(body, method);
        ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
        expression->types[expression->depth - 1] = TA_NUMBER;
        return true;
    }
    if (!ta_expect(reader, "(")) return false;
    expression->operators[expression->count++] = (ta_operator){.kind = TA_COLLECTION_CALL,
        .base = expression->depth, .function = method, .value_type = result};
    expression->wants_operand = true;
    return true;
}

/* Tagged-key methods evaluate all supplied arguments, pad missing values
 * with undefined, and discard excess values after evaluation. */
int ta_collection_arity(uint32_t method)
{
    if (method == TA_INTRINSIC_MAP_SET || method == TA_INTRINSIC_WEAK_MAP_SET) return 2;
    if (method == TA_INTRINSIC_MAP_CLEAR) return 0;
    if ((method >= TA_INTRINSIC_MAP_GET && method <= TA_INTRINSIC_MAP_DELETE) ||
        (method >= TA_INTRINSIC_WEAK_MAP_GET && method <= TA_INTRINSIC_WEAK_SET_DELETE)) return 1;
    return -1;
}

bool ta_collection_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_writer *writer = &body->writer;
    ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected Set method argument");
    uint8_t type = expression->types[--expression->depth];
    int needed = ta_collection_arity(call->function);
    if (call->kind == TA_COLLECTION_CALL && needed >= 0) {
        if (call->commas < (unsigned)needed) ta_box_value(body, type);
        else if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    } else if (call->commas != 0 || call->function == TA_INTRINSIC_SET_CLEAR) {
        if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    } else if (call->kind == TA_COLLECTION_CONSTRUCTOR) {
        if (ta_weak_collection_type(call->value_type) && type != TA_NULL && type != TA_VOID) {
            ta_box_value(body, type);
            call->opcode = TA_ITER_OPTIONAL;
        } else if (type == TA_ARRAY) call->function = call->value_type == TA_MAP ? TA_INTRINSIC_MAP_FROM_ARRAY : TA_INTRINSIC_SET_FROM_ARRAY;
        else if (type == TA_MAP && call->value_type == TA_MAP) call->function = TA_INTRINSIC_MAP_FROM_MAP;
        else if (type == TA_SET && call->value_type == TA_SET) call->function = TA_INTRINSIC_SET_FROM_SET;
        else if (type == TA_STRING && call->value_type == TA_SET) call->function = TA_INTRINSIC_SET_FROM_STRING;
        else if (type == TA_ITERATOR || type == TA_DYNAMIC || ta_collection_type(type) || type == TA_STRING) {
            ta_box_value(body, type);
            call->opcode = TA_ITER_OPTIONAL;
        } else if (type == TA_NULL) ta_write_byte(writer, TA_OP_DROP);
        else if (type != TA_VOID) return ta_error(reader, "unsupported collection iterable");
    } else if (type == TA_DYNAMIC) {
        call->function = call->function == TA_INTRINSIC_SET_ADD ? TA_INTRINSIC_SET_ADD_VALUE :
            call->function == TA_INTRINSIC_SET_HAS ? TA_INTRINSIC_SET_HAS_VALUE : TA_INTRINSIC_SET_DELETE_VALUE;
    } else {
        if (type == TA_VOID) ta_number_constant(writer, 0);
        else if (type != TA_NUMBER) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        ta_integer(writer, type);
    }
    return true;
}

/* These predicates never call ToNumber. The input type can decide the
 * result even when evaluating the input expression has side effects. */
bool ta_number_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    const ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected Number predicate argument");
    uint8_t type = expression->types[--expression->depth];
    ta_writer *writer = &body->writer;
    if (call->commas == 0 && type == TA_DYNAMIC) {
        ta_integer(writer, call->function);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMBER_PREDICATE);
        return true;
    }
    if (call->commas != 0 || type != TA_NUMBER) {
        if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
        if (call->commas == 0) ta_integer(writer, 0);
        return true;
    }
    if (call->function == TA_NUMBER_ISFINITE || call->function == TA_NUMBER_ISNAN) {
        ta_write_byte(writer, TA_OP_F64_ABS);
        bool nan = call->function == TA_NUMBER_ISNAN;
        ta_number_constant(writer, nan ? ta_binary64_infinity() : 0x1.fffffffffffffp+1023);
        ta_write_byte(writer, TA_OP_F64_LE);
        if (nan) ta_write_byte(writer, TA_OP_I32_EQZ);
    } else {
        uint32_t slot = ta_scratch_slot(body, TA_NUMBER);
        if (slot == UINT32_MAX) return ta_error(reader, "expression exceeds local limit");
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, slot);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, slot);
        ta_write_byte(writer, TA_OP_F64_TRUNC);
        /* x - trunc(x) is zero for integers, and NaN for either infinity. */
        ta_write_byte(writer, TA_OP_F64_SUB);
        ta_number_constant(writer, 0);
        ta_write_byte(writer, TA_OP_F64_EQ);
        if (call->function == TA_NUMBER_ISSAFEINTEGER) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, slot);
            ta_write_byte(writer, TA_OP_F64_ABS);
            ta_number_constant(writer, 0x1.fffffffffffffp+52);
            ta_write_byte(writer, TA_OP_F64_LE);
            ta_write_byte(writer, TA_OP_I32_AND);
        }
    }
    return true;
}

bool ta_conversion_argument(ta_reader *reader, ta_writer *writer, ta_expression *expression)
{
    ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected conversion argument");
    uint8_t type = expression->types[--expression->depth];
    if (call->commas == 0) call->value_type = type;
    else if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    return true;
}

/* Conversions happen after every argument expression has run. The first
 * value stays on the WASM stack across evaluation of unused arguments. */
bool ta_convert_value(ta_reader *reader, ta_body *body, const ta_operator *call)
{
    uint8_t input = call->value_type;
    ta_writer *writer = &body->writer;
    if (call->function == TA_DYNAMIC) {
        ta_emit_box_object(body, input, call->opcode);
    } else if (call->function == TA_STRING) {
        if (input == 0) ta_integer(writer, (uint32_t)INT32_MIN);
        else if (input != TA_STRING) {
            ta_box_value(body, input);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
        }
    } else if (call->function == TA_BOOLEAN) {
        if (!ta_truth(reader, body, input == 0 ? TA_VOID : input)) return false;
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_I32_EQZ);
    } else if (call->function == TA_NUMBER) {
        if (ta_object_type(input) || input == TA_SYMBOL) ta_box_value(body, input);
        if (input == TA_DYNAMIC || input == TA_SYMBOL || ta_object_type(input)) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_NUMBER);
        else if (input == TA_BIGINT) ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_TO_NUMBER);
        else if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
        else if (input == TA_NULL || input == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        else if (input == 0 || input == TA_VOID) ta_number_constant(writer, input == 0 ? 0 : ta_binary64_nan());
        else if (input != TA_NUMBER) return ta_error(reader, "unsupported Number conversion");
    } else if (input != TA_BIGINT) {
        if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_FROM_STRING);
        else if (input == TA_NUMBER || input == TA_BOOLEAN) {
            if (input == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
            ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_FROM_NUMBER);
        } else {
            ta_box_value(body, input == 0 ? TA_VOID : input);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_BIGINT);
        }
    }
    return true;
}

void ta_call_argument(ta_body *body, ta_expression *expr, const ta_operator *call)
{
    const ta_function *callee = &body->program->functions[call->function];
    if (call->commas >= callee->parameter_count || expr->depth != call->base + call->commas + 1) return;
    if (callee->parameter_types[call->commas] == TA_DYNAMIC) {
        uint8_t *type = &expr->types[expr->depth - 1];
        ta_box_value(body, *type);
        *type = TA_DYNAMIC;
    }
}

bool ta_object_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected method argument");
    uint8_t type = expr->types[--expr->depth];
    if (call->kind == TA_CONCAT_CALL || call->commas < call->opcode) ta_box_value(body, type);
    else if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return true;
}

bool ta_ignored_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    if (expr->depth != expr->operators[expr->count - 1].base + 1) return ta_error(reader, "expected method argument");
    if (expr->types[--expr->depth] != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return true;
}

bool ta_array_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected array method argument");
    uint8_t type = expr->types[--expr->depth];
    if (call->function == TA_INTRINSIC_ARRAY_IS_ARRAY && call->commas != 0) {
        if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    } else ta_box_value(body, type);
    return true;
}

bool ta_argument_locals(ta_reader *reader, ta_body *body, uint32_t count)
{
    while (body->argument_slot_count < count) {
        ta_function *fn = body->function;
        uint32_t slot = fn->parameter_count + fn->local_count;
        if (slot >= TA_MAX_LOCALS) return ta_error(reader, "arguments exceed local limit");
        fn->local_types[fn->local_count++] = TA_DYNAMIC;
        body->argument_slots[body->argument_slot_count++] = (uint8_t)slot;
    }
    return true;
}

bool ta_finish_math(ta_reader *reader, ta_body *body, const ta_operator *call, unsigned argc)
{
    uint8_t kind = ta_math_methods[call->function].kind;
    uint8_t opcode = ta_math_methods[call->function].opcode;
    if (kind == TA_MATH_HOST) {
        ta_call_intrinsic(body, TA_INTRINSIC_RANDOM_NEXT);
    } else if (!argc && kind != TA_MATH_WORD) {
        double identity = opcode == TA_OP_F64_MIN ? ta_binary64_infinity() :
            opcode == TA_OP_F64_MAX ? -ta_binary64_infinity() : ta_binary64_nan();
        ta_number_constant(&body->writer, identity);
    } else if (call->saved_slot) {
        unsigned pending = call->saved_slot;
        if (!ta_argument_locals(reader, body, pending - 1)) return false;
        for (unsigned i = pending - 1; i; --i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        for (unsigned i = 0; i < pending; ++i) {
            if (i) {
                unsigned slot = body->argument_slots[i - 1];
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
                ta_box_value(body, TA_VOID);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
            }
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
            ta_lower_math_operand(body, kind, opcode, i || argc > pending);
        }
    }
    if (kind == TA_MATH_WORD) {
        unsigned arity = opcode == TA_OP_I32_MUL ? 2u : 1u;
        for (unsigned i = argc; i < arity; ++i) ta_integer(&body->writer, 0);
        ta_write_byte(&body->writer, opcode);
        ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
    }
    return true;
}

/* Once all argument expressions finish, save the tail in frame locals,
 * then append left to right. Calls of any arity share these slots, since
 * no user code runs during the append. A one-element constructor needs no spill. */
bool ta_finish_array_call(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator call = expr->operators[expr->count - 1];
    unsigned count = call.commas + (expr->wants_operand ? 0u : 1u);
    if (!expr->wants_operand && !ta_array_argument(reader, body, expr)) return false;
    if (call.function == TA_INTRINSIC_ARRAY_IS_ARRAY) {
        if (count == 0) ta_box_value(body, TA_VOID);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_IS_ARRAY);
    } else if (call.function == TA_INTRINSIC_ARRAY_SINGLE && count == 1) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_SINGLE);
    else {
        unsigned tail = count > 0 ? count - 1 : 0;
        if (!ta_argument_locals(reader, body, tail)) return false;
        for (unsigned i = tail; i > 0; --i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        for (unsigned i = 0; i < count; ++i) {
            if (i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i - 1]);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        }
    }
    expr->types[expr->depth++] = call.value_type;
    return true;
}

/* The method was resolved before evaluating its arguments. Dispatch an
 * override with the original receiver and arguments, or enter the linked
 * library body with an explicit distinction between missing and undefined. */
static bool ta_open_method_dispatch(ta_reader *reader, ta_body *body, uint32_t count)
{
    if (!ta_argument_locals(reader, body, count)) return false;
    const uint8_t *slots = body->argument_slots;
    for (uint32_t i = count; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(0));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_I64);
    return true;
}

static void ta_close_method_dispatch(ta_body *body, uint32_t kept, uint32_t argc)
{
    ta_write_byte(&body->writer, TA_OP_ELSE);
    for (uint32_t i = 0; i < body->program->arity + 2; ++i) {
        if (i < kept) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        else ta_box_value(body, TA_VOID);
    }
    ta_integer(&body->writer, argc);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_write_byte(&body->writer, TA_OP_END);
}

bool ta_call_concat(ta_reader *reader, ta_body *body, uint32_t argc)
{
    if (!ta_open_method_dispatch(reader, body, argc + 2)) return false;
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    for (uint32_t i = 0; i < argc + 2; ++i) {
        if (i == 1) continue; /* slot 1 is the method */
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_CONCAT_ITEM);
    }
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_CONCAT_FINISH);
    ta_box_value(body, TA_ARRAY);
    ta_close_method_dispatch(body, argc + 2, argc);
    return true;
}

bool ta_call_checked_builtin(ta_reader *reader, ta_body *body, ta_operator call)
{
    unsigned argc = call.commas;
    if (!ta_open_method_dispatch(reader, body, argc + 2)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[0]);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
    const unsigned signature = ta_intrinsics[call.function].type;
    for (unsigned i = 1; i < ta_signatures[signature].count; ++i) {
        if (i <= argc) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i + 1]);
        else ta_box_value(body, TA_VOID);
        if (ta_signatures[signature].arguments[i] == TA_NUMBER)
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
    }
    ta_call_intrinsic(body, (uint8_t)call.function);
    ta_box_value(body, ta_native_methods[ta_intrinsics[call.function].native].result);
    ta_close_method_dispatch(body, argc + 2, argc);
    return true;
}

/* A JSON call whose arguments are on the stack, boxed and padded to the intrinsic's count. */
bool ta_call_json(ta_reader *reader, ta_body *body, ta_operator call)
{
    uint8_t intrinsic = (uint8_t)call.function;
    bool parse = intrinsic == TA_INTRINSIC_JSON_PARSE || intrinsic == TA_INTRINSIC_JSON_PARSE_TWO ||
        intrinsic == TA_INTRINSIC_JSON_PARSE_LIBRARY;
    uint32_t guest = TA_CALL_LOWERED + (parse ? TA_LOWERED_JSONPARSE : TA_LOWERED_JSONSTRINGIFY);
    ta_writer *writer = &body->writer;
    if (call.function & TA_JSON_GUEST) {
        if (call.opcode < 3) ta_box_value(body, TA_VOID); /* JSON.parse has no option. */
        ta_call_definition(body, guest);
        return true;
    }
    if (!ta_argument_locals(reader, body, 4)) return false;
    const uint8_t *slots = body->argument_slots;
    for (uint32_t i = 3; i > 0; --i) ta_index_instruction(writer, TA_OP_LOCAL_SET, slots[i - 1]);
    for (uint32_t i = 0; i < 3; ++i) ta_index_instruction(writer, TA_OP_LOCAL_GET, slots[i]);
    ta_call_intrinsic(body, intrinsic);
    ta_index_instruction(writer, TA_OP_LOCAL_TEE, slots[3]);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(TA_NULL) | 1); /* The serializer's "guest code" answer, not a guest's null. */
    ta_write_byte(writer, TA_OP_I64_EQ);
    ta_write_byte(writer, TA_OP_IF);
    ta_write_byte(writer, TA_I64);
    for (uint32_t i = 0; i < 3; ++i) ta_index_instruction(writer, TA_OP_LOCAL_GET, slots[i]);
    ta_call_definition(body, guest);
    ta_write_byte(writer, TA_OP_ELSE);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots[3]);
    ta_write_byte(writer, TA_OP_END);
    return true;
}

bool ta_call_visitor(ta_reader *reader, ta_body *body, ta_operator call, uint32_t argc)
{
    uint32_t count = 2u + call.opcode;
    if (!ta_open_method_dispatch(reader, body, count)) return false;
    const uint8_t *slots = body->argument_slots;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_UNPACK);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_integer(&body->writer, argc >= 2);
    uint32_t reducer = 0;
    const ta_token *tokens = reader->source->tokens;
    if (ta_array_visitors[call.function].numeric && call.saved_slot + 1 < reader->source->count &&
        (ta_is(tokens[call.saved_slot + 1], ",") || ta_is(tokens[call.saved_slot + 1], ")")) &&
        !ta_local(body, tokens[call.saved_slot].text)) {
        uint32_t id = ta_callable(body->program, reader->source_index, tokens[call.saved_slot].text);
        if (id != UINT32_MAX) {
            const ta_function *fn = &body->program->functions[id];
            bool scalar = fn->parameter_count <= 3 && fn->result_type == TA_NUMBER;
            for (uint32_t i = 0; scalar && i < fn->parameter_count; ++i) scalar = fn->parameter_types[i] == TA_NUMBER;
            if (scalar && (ta_leaf_expression(fn) || ta_inline_branch_body(fn, fn->parameter_count))) reducer = id + 1;
        }
    }
    ta_call_definition(body, TA_CALL_VISITOR + reducer * TA_ARRAY_VISITORS + call.function);
    ta_box_value(body, ta_array_visitors[call.function].result);
    ta_close_method_dispatch(body, count, argc);
    return true;
}
