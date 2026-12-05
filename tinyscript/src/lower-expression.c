/* Lowering of expressions: operands, global and binding access, updates, conditionals, templates,
 * construction and optional chains. */
#include "compiler-internal.h"

/* A planned global (d-planned-globals) is absent to feature detection: typeof
 * reads the global object, which lacks it. Any other use is refused when it
 * runs unless the program defined the name. Returns its index + 1, else 0. */
static uint32_t ta_planned_global(ta_token name)
{
    for (size_t i = 0; i < sizeof ta_planned_globals / sizeof ta_planned_globals[0]; ++i)
        if (ta_is(name, ta_planned_globals[i])) return (uint32_t)i + 1;
    return 0;
}

/* Implemented globals that are not yet realm values have a distinct diagnostic.
 * An arbitrary unbound identifier is valid source and can throw at runtime. */
int ta_global_type(ta_token name)
{
    for (size_t i = 0; i < sizeof ta_global_names / sizeof ta_global_names[0]; ++i)
        if (ta_is(name, ta_global_names[i].name)) return ta_global_names[i].type;
    return -1;
}

bool ta_throw_error(ta_reader *reader, ta_body *body, uint32_t kind, ta_bytes message)
{
    ta_integer(&body->writer, kind);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = message})) return false;
    ta_box_value(body, TA_STRING);
    ta_box_value(body, TA_VOID);
    ta_call_intrinsic(body, TA_INTRINSIC_ERROR_NEW);
    ta_box_value(body, TA_RECORD);
    body->program->exception_tag = true;
    ta_index_instruction(&body->writer, TA_OP_THROW, 0);
    return true;
}

static bool ta_reference_error(ta_reader *reader, ta_body *body, ta_token name, bool initializing)
{
    ta_bytes suffix = ta_text(initializing ? " is uninitialized" : " is not defined");
    uint8_t *text = ta_allocate(body->program->scratch, name.text.length + suffix.length, 1);
    if (!text) return ta_error(reader, "reference diagnostic exceeds compiler workspace");
    ta_copy(text, name.text.data, name.text.length);
    ta_copy(text + name.text.length, suffix.data, suffix.length);
    return ta_throw_error(reader, body, TA_ERROR_REFERENCEERROR, (ta_bytes){text, name.text.length + suffix.length});
}

void ta_environment_op(ta_body *body, uint32_t name, uint32_t operation)
{
    ta_integer(&body->writer, name);
    ta_integer(&body->writer, operation);
    ta_call_intrinsic(body, TA_INTRINSIC_SCRIPT_ENVIRONMENT);
}

void ta_global_has(ta_body *body, uint32_t name)
{
    if (body->program->script_entries) {
        ta_environment_op(body, name, TA_ENV_PRESENT);
        ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        return;
    }
    ta_integer(&body->writer, name);
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
    ta_box_value(body, TA_RECORD);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_HAS);
}

/* A planned global that the program has not defined is refused where it is
 * used, naming the feature; any other absent name is a ReferenceError. */
bool ta_require_reference(ta_reader *reader, ta_body *body, ta_token name)
{
    ta_write_byte(&body->writer, TA_OP_I32_EQZ);
    ta_empty_block(&body->writer, TA_OP_IF);
    uint32_t planned = ta_planned_global(name);
    if (planned) {
        ta_integer(&body->writer, planned - 1);
        ta_call_intrinsic(body, TA_INTRINSIC_PLANNED_GLOBAL);
        ta_write_byte(&body->writer, TA_OP_DROP);
    } else if (!ta_reference_error(reader, body, name, false)) return false;
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

/* A compound assignment or update reads its reference before evaluating the
 * RHS. After this check the ordinary binding emitter can use the global key. */
bool ta_global_update_target(ta_reader *reader, ta_body *body, ta_token name, ta_binding *out)
{
    if (!name.identifier || ta_callable(body->program, reader->source_index, name.text) != UINT32_MAX)
        return ta_error(reader, "unsupported update target");
    uint32_t key;
    if (!ta_intern_string(reader, body, name, &key, NULL)) return false;
    ta_global_has(body, key);
    if (!ta_require_reference(reader, body, name)) return false;
    *out = (ta_binding){.name = name.text, .slot = key, .global = true, .writable = true,
                        .type = TA_DYNAMIC, .declaration = UINT32_MAX};
    return true;
}

static bool ta_global_read(ta_reader *reader, ta_body *body, ta_token name, bool required)
{
    ta_binding session;
    if (ta_session_binding(reader, name.text, &session)) {
        ta_get_binding(body, &session);
        return true;
    }
    if (required) {
        for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i) {
            unsigned id = ta_initial_globals[i];
            if (ta_is(name, ta_native_methods[id].name)) {
                ta_integer(&body->writer, id);
                ta_call_intrinsic(body, TA_INTRINSIC_READ_INTRINSIC_BINDING);
                return true;
            }
        }
    }
    uint32_t offset;
    if (!ta_intern_string(reader, body, name, &offset, NULL)) return false;
    if (required && ta_planned_global(name)) {
        ta_global_has(body, offset);
        if (!ta_require_reference(reader, body, name)) return false;
        required = false;
    }
    if (body->program->script_entries || ta_is(name, "Number") || ta_is(name, "BigInt") ||
        ta_is(name, "String") || ta_is(name, "Object")) {
        ta_environment_op(body, offset, required ? TA_ENV_READ : TA_ENV_OPTIONAL);
        return true;
    }
    if (required) {
        ta_global_has(body, offset);
        if (!ta_require_reference(reader, body, name)) return false;
    }
    ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
    ta_integer(&body->writer, offset);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_READ_FIELD);
    return true;
}

/* A bare unresolved reference under typeof has a special evaluation rule.
 * Member access and calls still evaluate the reference normally. */
static bool ta_typeof_reference(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_reader look = *reader;
    uint32_t groups = 0;
    while (ta_take(&look, "(")) ++groups;
    ta_token name = ta_peek(&look);
    if (name.kind != TA_WORD || ta_is(name, "true") || ta_is(name, "false") || ta_is(name, "null") ||
        ta_is(name, "undefined") || ta_is(name, "NaN") || ta_is(name, "Infinity") || ta_is(name, "typeof") ||
        ta_is(name, "new") || ta_is(name, "void") || ta_local(body, name.text) != NULL) return false;
    ++look.position;
    while (groups != 0) {
        if (!ta_take(&look, ")")) return false;
        --groups;
    }
    ta_token next = ta_peek(&look);
    if (ta_is(next, ".") || ta_is(next, "[") || ta_is(next, "(") || ta_is(next, "?.")) return false;
    if (ta_equal(name.text, body->initializing) || ta_module_name(body->program, reader->source_index, name.text)) return false;
    int global = ta_global_type(name);
    if (!name.identifier && global < 0) return false;
    if (ta_callable(body->program, reader->source_index, name.text) != UINT32_MAX)
        ta_emit_type_name(&body->writer, TA_NAME_FUNCTION);
    else if (global >= 0 && !ta_is(name, "globalThis"))
        ta_emit_type_name(&body->writer, (unsigned)global);
    else {
        if (!ta_global_read(reader, body, name, false)) return false;
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TYPEOF);
    }
    reader->position = look.position;
    expr->types[expr->depth++] = TA_STRING;
    expr->wants_operand = false;
    return true;
}

/* Static Array factories and instance methods share argument evaluation.
 * A fresh receiver is private until construction completes. */
static bool ta_array_factory(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    bool construct = ta_take(reader, "new");
    ++reader->position; /* Array */
    uint8_t operation = TA_INTRINSIC_ARRAY_SINGLE;
    if (!construct && ta_take(reader, ".")) {
        if (ta_take(reader, "prototype")) {
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_PROTOTYPE);
            expr->types[expr->depth++] = TA_ARRAY;
            expr->wants_operand = false;
            return true;
        }
        if (ta_take(reader, "isArray")) operation = TA_INTRINSIC_ARRAY_IS_ARRAY;
        else if (ta_take(reader, "of")) operation = TA_INTRINSIC_ARRAY_APPEND;
        else return ta_error(reader, "unsupported static Array method");
    }
    if (!ta_collection_types(reader, false)) return false;
    if (operation != TA_INTRINSIC_ARRAY_IS_ARRAY) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    if (construct && !ta_is(ta_peek(reader), "(")) {
        expr->types[expr->depth++] = TA_ARRAY;
        expr->wants_operand = false;
        return true;
    }
    if (!ta_expect(reader, "(")) return false;
    expr->operators[expr->count++] = (ta_operator){.kind = TA_ARRAY_CALL, .base = expr->depth,
        .function = operation, .value_type = operation == TA_INTRINSIC_ARRAY_IS_ARRAY ? TA_BOOLEAN : TA_ARRAY};
    return true;
}

bool ta_update_token(ta_token token)
{
    return ta_is(token, "++") || ta_is(token, "--");
}

bool ta_widen_binding(ta_reader *reader, ta_body *body, const ta_binding *binding, const char *reason)
{
    if (!body->original_intrinsics && binding && binding->writable && !binding->cell && binding->declaration && binding->declaration != UINT32_MAX) {
        ta_token *declaration = &reader->source->tokens[binding->declaration - 1];
        if (!declaration->widened) {
            declaration->widened = true;
            body->widen_local = true;
            return false;
        }
    }
    return ta_error(reader, reason);
}

/* A generated namespace module's __namespace__(): the module's namespace object, from its
 * descriptor (d-namespace-object). Only that module's text names it; elsewhere the name is an
 * ordinary unresolved identifier. Exported functions become addressed, as a reference makes them. */
static bool ta_lower_module_namespace(ta_reader *reader, ta_body *body)
{
    const ta_namespace_plan *plan = ta_namespace_plan_of(body->program, reader->source_index);
    const ta_token *tokens = reader->source->tokens;
    if (!plan || !plan->exports || reader->position + 2 >= reader->source->count ||
        !ta_is(tokens[reader->position + 1], "(") || !ta_is(tokens[reader->position + 2], ")"))
        return ta_error(reader, "malformed module namespace");
    for (uint32_t i = 0; i < plan->count; ++i)
        if (plan->exports[i].function != UINT32_MAX && !ta_address_definition(body->program, plan->exports[i].function))
            body->writer.failed = true;
    ta_integer(&body->writer, plan->index);
    ta_call_intrinsic(body, TA_INTRINSIC_NAMESPACE_NEW);
    reader->position += 2;
    return true;
}

void ta_check_initialized(ta_body *body, uint32_t flag)
{
    if (!flag) return;
    ta_index_instruction(&body->writer, TA_OP_GLOBAL_GET, flag - 1);
    ta_call_intrinsic(body, TA_INTRINSIC_MODULE_INITIALIZED);
}

void ta_get_binding(ta_body *body, const ta_binding *b)
{
    if (b->session) {
        ta_integer(&body->writer, b->slot);
        ta_call_intrinsic(body, TA_INTRINSIC_SESSION_READ);
        return;
    }
    if (b->global) {
        if (body->program->script_entries) ta_environment_op(body, b->slot, TA_ENV_READ);
        else {
            ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
            ta_integer(&body->writer, b->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_READ_FIELD);
        }
        return;
    }
    ta_check_initialized(body, b->flag);
    ta_index_instruction(&body->writer, b->module ? TA_OP_GLOBAL_GET : TA_OP_LOCAL_GET, b->slot);
    if (b->cell) ta_call_intrinsic(body, TA_INTRINSIC_CELL_READ);
}

void ta_set_binding(ta_body *body, const ta_binding *b)
{
    if (b->global || b->session) {
        ta_integer(&body->writer, b->slot);
        ta_call_intrinsic(body, b->session ? TA_INTRINSIC_SESSION_WRITE : TA_INTRINSIC_GLOBAL_PUT);
        return;
    }
    ta_check_initialized(body, b->flag);
    if (b->cell) ta_call_intrinsic(body, TA_INTRINSIC_CELL_WRITE);
    else ta_index_instruction(&body->writer, b->module ? TA_OP_GLOBAL_SET : TA_OP_LOCAL_SET, b->slot);
}

bool ta_update_local(ta_reader *reader, ta_body *body, const ta_binding *binding, uint8_t opcode,
                            ta_update_result result)
{
    if (binding && !binding->writable) {
        reader->position += 2;
        ta_get_binding(body, binding);
        ta_box_value(body, binding->type);
        ta_integer(&body->writer, 0);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        return ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Assignment to a read-only binding"));
    }
    if (!binding || (binding->type != TA_NUMBER &&
        binding->type != TA_DYNAMIC && binding->type != TA_BIGINT))
        return ta_widen_binding(reader, body, binding, "update needs a writable numeric or dynamically typed local");
    uint32_t saved = 0;
    if (result == TA_POSTFIX_UPDATE || (result == TA_PREFIX_UPDATE && binding->cell)) {
        saved = ta_scratch_slot(body, binding->type);
        if (saved == UINT32_MAX) return ta_error(reader, "update exceeds local limit");
    }
    reader->position += 2;
    if (binding->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, binding->slot);
    ta_get_binding(body, binding);
    if (result == TA_POSTFIX_UPDATE) {
        if (binding->type == TA_DYNAMIC) {
            /* Preserve ToNumeric(old), including signed zero and BigInt. */
            ta_integer(&body->writer, 0);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        }
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    }
    if (binding->type == TA_NUMBER) {
        ta_number_constant(&body->writer, 1);
        ta_write_byte(&body->writer, opcode);
    } else {
        ta_box_value(body, binding->type);
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, opcode == TA_OP_F64_ADD ? 1 : -1);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        if (binding->type == TA_BIGINT) ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
    }
    if (result == TA_PREFIX_UPDATE && binding->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    ta_set_binding(body, binding);
    if (result == TA_PREFIX_UPDATE && !binding->cell) ta_get_binding(body, binding);
    else if (result != TA_DISCARD_UPDATE) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    return true;
}

/* The early errors of an AwaitExpression (15.8.1, 13.15.1): a keyword spelled with escapes, one
 * with no operand, one a new expression would take as its constructor, and one in parentheses
 * an assignment takes as its target. */
static bool ta_await_operand(ta_reader *reader, const ta_expression *expression)
{
    const ta_tokens *source = reader->source;
    uint32_t at = reader->position;
    if (source->tokens[at].escaped_identifier) return ta_early_error(reader, "await cannot contain escapes");
    if (ta_pending_construct(expression)) return ta_early_error(reader, "new cannot take an await expression");
    static const char *const ends[] = {";", ")", "]", "}", ",", ":", "=", "?", "=>"};
    if (at + 1 >= source->count) return ta_early_error(reader, "await needs an operand");
    for (size_t i = 0; i < sizeof ends / sizeof ends[0]; ++i)
        if (ta_is(source->tokens[at + 1], ends[i])) return ta_early_error(reader, "await needs an operand");
    if (at == 0 || !ta_is(source->tokens[at - 1], "(")) return true;
    uint32_t depth = 1, close = at;
    while (++close < source->count && depth) {
        if (ta_is(source->tokens[close], "(") || ta_is(source->tokens[close], "[") || ta_is(source->tokens[close], "{")) ++depth;
        else if (ta_is(source->tokens[close], ")") || ta_is(source->tokens[close], "]") || ta_is(source->tokens[close], "}")) --depth;
    }
    uint8_t opcode;
    if (!depth && close < source->count && ta_assignment_opcode(source->tokens[close], &opcode))
        return ta_early_error(reader, "an await expression is not an assignment target");
    return true;
}

/* Whether an operand here may be an AssignmentExpression: at the start, in
 * a group, an argument, an element, a key, a conditional's arm, after yield
 * or another assignment, but not as an operator's operand (x + y = 1). */
static bool ta_assignment_target(const ta_expression *expression)
{
    if (!expression->count) return expression->depth == 0;
    uint8_t kind = expression->operators[expression->count - 1].kind;
    if (kind == TA_NEW_TARGET || kind == TA_CLASS_HERITAGE || kind == TA_OPTIONAL_CHAIN) return false;
    return kind < TA_UNARY || kind == TA_ALTERNATE || kind == TA_YIELD_EXPRESSION || kind == TA_ARRAY_WRITE;
}

static bool ta_operand(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_token token = ta_peek(reader);
    if (ta_is(token, "arguments") || (ta_is(token, "typeof") && reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "arguments"))) {
        const ta_lexical *scope = ta_nonarrow_scope(body);
        if (scope && scope->initializer) return ta_early_error(reader, "arguments is forbidden in a class initializer");
    }
    if (ta_is(token, "delete")) {
        ++reader->position;
        /* Strict code: deleting a non-configurable property throws (13.5.1.2). */
        expression->operators[expression->count++] = (ta_operator){.kind = TA_DELETE_EXPRESSION, .precedence = 11,
            .base = expression->depth, .opcode = 1};
        return true;
    }
    if (token.identifier && reader->position + 1 < reader->source->count && ta_assignment_target(expression)) {
        uint8_t opcode;
        if (ta_assignment_opcode(reader->source->tokens[reader->position + 1], &opcode)) {
            uint8_t type = ta_assignment_value(reader, body);
            if (!type) return false;
            expression->types[expression->depth++] = type;
            expression->wants_operand = false;
            return true;
        }
    }
    if (ta_private_identifier(token)) { /* #x in o: the name's private symbol, which `in` asks of o. */
        const ta_binding *name = ta_local(body, token.text);
        if (reader->position + 1 >= reader->source->count || !ta_is(reader->source->tokens[reader->position + 1], "in"))
            return ta_early_error(reader, "a private name stands only before in");
        if (!name) return ta_early_error(reader, "undeclared private name");
        ta_get_binding(body, name);
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    bool identifier = token.identifier || ta_is(token, "undefined") || ta_is(token, "NaN") || ta_is(token, "Infinity");
    /* Some builtin members have direct value lowerings. Deletion requires
     * the property reference on the live global object instead. */
    bool property_global = reader->position + 2 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], ".") &&
        (ta_delete_subject(reader, expression, expression->count, reader->position + 3) ||
         ta_delayed_call(reader, expression, expression->count, reader->position + 3));
    bool optional_global = reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "?.");
    if ((property_global || optional_global) &&
        token.identifier && !ta_local(body, token.text) &&
        !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX) {
        if (!ta_global_read(reader, body, token, true)) return false;
        ++reader->position;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }
    ta_operator *deletion = identifier ? ta_delete_subject(reader, expression, expression->count, reader->position + 1) : NULL;
    if (deletion) return ta_early_error(reader, "cannot delete an unqualified identifier in strict code");
    if (ta_is_new_target(reader->source->tokens, reader->position, reader->source->count)) {
        const ta_binding *target = ta_local(body, ta_text("new.target"));
        if (!target) return ta_early_error(reader, "new.target requires an enclosing function");
        if (target->type == TA_VOID) ta_box_value(body, TA_VOID);
        else ta_get_binding(body, target);
        reader->position += 3;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }
    if (token.identifier && !token.closure && ta_equal(token.text, body->initializing) && !ta_local(body, token.text)) {
        if (!ta_reference_error(reader, body, token, true)) return false;
        ++reader->position;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }

    if (reader->position + 1 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 1];
        bool prefix = ta_update_token(token);
        if (prefix || (token.kind == TA_WORD && ta_update_token(next) && ta_same_line_after(reader))) {
            if (prefix && reader->position + 2 < reader->source->count) {
                ta_token tail = reader->source->tokens[reader->position + 2];
                if (ta_is(tail, ".") || ta_is(tail, "[") || ta_is(tail, "(") || ta_is(tail, "?.") ||
                    tail.kind == TA_TEMPLATE_BEGIN) {
                    /* ++o.x: the member reference that follows takes the update (ta_update_operation). */
                    ++reader->position;
                    expression->operators[expression->count++] = (ta_operator){.kind = TA_UPDATE_EXPRESSION,
                        .precedence = 11, .base = expression->depth, .opcode = ta_is(token, "++") ? TA_OP_F64_ADD : TA_OP_F64_SUB};
                    return true;
                }
            }
            ta_binding location;
            ta_binding *binding = ta_resolve_value(reader, body, prefix ? next.text : token.text, &location);
            uint8_t opcode = ta_is(prefix ? token : next, "++") ? TA_OP_F64_ADD : TA_OP_F64_SUB;
            if (!binding) {
                if (!ta_global_update_target(reader, body, prefix ? next : token, &location)) return false;
                binding = &location;
            }
            if (!ta_update_local(reader, body, binding, opcode, prefix ? TA_PREFIX_UPDATE : TA_POSTFIX_UPDATE)) return false;
            expression->types[expression->depth++] = binding->type;
            expression->wants_operand = false;
            return true;
        }
    }
    if (token.identifier && !ta_local(body, token.text)) {
        const ta_module_binding *b = ta_module_name(body->program, reader->source_index, token.text);
        if (b) {
            ta_check_initialized(body, b->flag);
            ta_index_instruction(&body->writer, TA_OP_GLOBAL_GET, b->index);
            expression->types[expression->depth++] = b->type;
            expression->wants_operand = false;
            ++reader->position;
            return true;
        }
    }
    if (ta_is(token, "exchange") && reader->compilation->sources[reader->source_index].text.data == ta_host_source) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 2, .function = TA_INTRINSIC_HOST_REQUEST, .value_type = TA_DYNAMIC};
        return true;
    }
    if (ta_is(token, "compileSource") && reader->compilation->sources[reader->source_index].text.data == ta_compiler_source) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 2, .function = TA_INTRINSIC_COMPILE_SOURCE, .value_type = TA_DYNAMIC};
        return true;
    }
    if (body->library && body->reducer && (ta_is(token, "numericReducer") || ta_is(token, "numberSpan"))) {
        bool numeric = ta_is(token, "numericReducer");
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = numeric ? TA_REDUCER_CALL : TA_OBJECT_CALL, .base = expression->depth, .opcode = 3,
            .function = numeric ? body->reducer - 1 : TA_INTRINSIC_ARRAY_NUMBER_SPAN,
            .value_type = TA_NUMBER, .code_start = body->writer.output->length};
        return true;
    }
    /* The drivers' modules are library bodies that are compiled as modules (ta_link_promise). */
    bool library = body->library || reader->source_index + 1 == body->program->promise_source ||
        reader->source_index + 1 == body->program->async_generator_source;
    if (library && (ta_is(token, "invokeCallback") || ta_is(token, "requireCallable"))) {
        bool invoke = ta_is(token, "invokeCallback");
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = invoke ? TA_METHOD_CALL : TA_OBJECT_CALL, .base = expression->depth,
            .opcode = invoke ? (uint8_t)(2 + body->program->arity) : 1,
            .function = TA_INTRINSIC_DISPATCH_SLOT, .value_type = invoke ? TA_DYNAMIC : TA_BOOLEAN};
        return true;
    }
    if (library && ta_is(token, "speciesKey")) {
        ++reader->position;
        ta_integer(&body->writer, (uint32_t)TA_WELL_KNOWN_SPECIES);
        expression->types[expression->depth++] = TA_SYMBOL;
        expression->wants_operand = false;
        return true;
    }
    if (body->library && ta_is(token, "speciesResult")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_FUNCTION_CALL, .base = expression->depth,
            .function = body->program->species_result, .code_start = body->writer.output->length};
        return true;
    }
    if (body->library && ta_is(token, "regexpExec")) { /* %RegExp.prototype.exec%, which no program can replace. */
        ++reader->position;
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_EXEC);
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }
    for (unsigned k = 0; body->library && token.identifier && k < TA_LOWERED_COUNT; ++k) {
        if (!ta_lowered_visitors[k].wide || !ta_is(token, ta_lowered_visitors[k].name)) continue;
        ++reader->position; /* A lowered member the wider visitor links (array-visitors.xsl). */
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_FUNCTION_CALL, .base = expression->depth,
            .function = body->program->wide_lowered[k], .code_start = body->writer.output->length};
        return true;
    }
    if (body->library && ta_is(token, "defaultSpecies")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 1, .function = TA_INTRINSIC_ARRAY_DEFAULT_SPECIES, .value_type = TA_BOOLEAN};
        return true;
    }
    if (body->library && ta_is(token, "libraryVisit")) { /* A stub's call of the library image's visitor. */
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 4, .function = TA_INTRINSIC_LIBRARY_VISIT, .value_type = TA_DYNAMIC};
        return true;
    }
    if (library && ta_is(token, "promiseOperation")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 3, .function = TA_INTRINSIC_PROMISE_OPERATION, .value_type = TA_DYNAMIC};
        return true;
    }
    if (body->library && ta_is(token, "defineResult")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 3, .function = TA_INTRINSIC_ARRAY_DEFINE_ELEMENT, .value_type = TA_DYNAMIC};
        return true;
    }
    if (body->library && ta_is(token, "failEmptyReduce")) {
        ++reader->position;
        if (!ta_expect(reader, "(") || !ta_expect(reader, ")")) return false;
        ta_call_intrinsic(body, TA_INTRINSIC_EMPTY_REDUCE);
        ta_write_byte(&body->writer, TA_OP_DROP);
        expression->types[expression->depth++] = TA_VOID;
        expression->wants_operand = false;
        return true;
    }
    if (ta_take(reader, "super")) {
        const ta_binding *callee = ta_local(body, ta_text("super.callee"));
        const ta_binding *target = ta_local(body, ta_text("new.target"));
        const ta_binding *self = ta_local(body, ta_text("this"));
        if (ta_is(ta_peek(reader), ".") || ta_is(ta_peek(reader), "[")) {
            if (!self || !ta_local(body, ta_text("super.home"))) return ta_early_error(reader, "super property requires an enclosing method");
            ta_get_binding(body, self);
            ta_write_byte(&body->writer, TA_OP_DROP);
            if (ta_take(reader, "[")) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_SUPER_KEY, .base = expression->depth};
                return true;
            }
            ++reader->position;
            ta_token key = ta_peek(reader);
            uint32_t name;
            if (key.kind != TA_WORD || !ta_intern_string(reader, body, key, &name, NULL)) return false;
            ta_integer(&body->writer, name);
            ta_box_value(body, TA_STRING);
            ++reader->position;
            return ta_super_get(reader, body, expression);
        }
        if (!ta_take(reader, "(") || !callee || !target || !self || !self->cell)
            return ta_early_error(reader, "super() requires a derived constructor");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, self->slot);
        ta_get_binding(body, target);
        ta_get_binding(body, callee);
        ta_call_intrinsic(body, TA_INTRINSIC_SUPER_CONSTRUCTOR);
        expression->operators[expression->count++] = (ta_operator){.kind = TA_CONSTRUCT_CALL,
            .base = expression->depth, .opcode = (uint8_t)body->program->arity,
            .value_type = TA_DYNAMIC, .has_object = true};
        return true;
    }
    if (token.class_end) return ta_class_start(reader, body, expression);
    if (token.closure) {
        if (!ta_emit_closure(reader, body, token.closure)) return false;
        expression->types[expression->depth++] = TA_FUNCTION;
        expression->wants_operand = false;
        return true;
    }
    if (ta_take(reader, "typeof")) {
        if (ta_typeof_reference(reader, body, expression)) return true;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_TYPEOF, .precedence = 11};
        return true;
    }
    ta_token constructor = token;
    if (ta_is(token, "new") && reader->position + 1 < reader->source->count)
        constructor = reader->source->tokens[reader->position + 1];
    bool direct_new = ta_is(token, "new") && !ta_module_name(body->program, reader->source_index, constructor.text) &&
        !ta_local(body, constructor.text) && ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX;
    if (direct_new && reader->position + 2 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 2];
        direct_new = !ta_is(next, ".") && !ta_is(next, "[");
    }
    if (ta_is(constructor, "RegExp") && !ta_local(body, constructor.text) &&
        ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX &&
        reader->position + 2 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ".") &&
        ta_is(reader->source->tokens[reader->position + 2], "prototype")) {
        reader->position += 3;
        ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_PROTOTYPE);
        expression->types[expression->depth++] = TA_RECORD;
        expression->wants_operand = false;
        return true;
    }
    if (body->library && ta_is(constructor, "Array") && !ta_local(body, constructor.text) &&
        ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX)
        return ta_array_factory(reader, body, expression);
    if (ta_take(reader, "new")) {
        ta_token name = ta_peek(reader);
        if (direct_new && ta_is(name, "WeakRef")) {
            ++reader->position;
            if (!ta_collection_types(reader, false)) return false;
            if (ta_take(reader, "(")) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
                    .function = TA_INTRINSIC_WEAK_REF_NEW, .opcode = 1, .value_type = TA_WEAK_REF};
            } else {
                ta_box_value(body, TA_VOID);
                ta_call_intrinsic(body, TA_INTRINSIC_WEAK_REF_NEW);
                expression->types[expression->depth++] = TA_WEAK_REF;
                expression->wants_operand = false;
            }
            return true;
        }
        bool weak = ta_is(name, "WeakMap") || ta_is(name, "WeakSet");
        bool map = ta_is(name, "Map") || ta_is(name, "WeakMap");
        if (!direct_new || (!weak && !map && !ta_is(name, "Set"))) {
            expression->operators[expression->count++] = (ta_operator){.kind = TA_NEW_TARGET, .base = expression->depth};
            return true;
        }
        ++reader->position;
        if (!ta_collection_types(reader, map)) return false;
        uint8_t kind = map ? TA_MAP : TA_SET;
        uint8_t make = map ? TA_INTRINSIC_MAP_NEW : TA_INTRINSIC_SET_NEW;
        if (weak) {
            kind = map ? TA_WEAK_MAP : TA_WEAK_SET;
            make = map ? TA_INTRINSIC_WEAK_MAP_NEW : TA_INTRINSIC_WEAK_SET_NEW;
        }
        if (ta_take(reader, "(")) {
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_COLLECTION_CONSTRUCTOR, .base = expression->depth, .function = make, .value_type = kind};
        } else {
            ta_call_intrinsic(body, make);
            expression->types[expression->depth++] = kind;
            expression->wants_operand = false;
        }
        return true;
    }
    /* Number(value) reaches its guest conversion only where the program names Number (lower-protocol.c). */
    if (!body->library && token.text.length == 6 && ta_is(token, "Number") && !ta_local(body, token.text)) {
        body->program->names_number = true;
        if (reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], "("))
            body->program->extended_visitors = true;
    }
    if (body->original_intrinsics && !ta_pending_construct(expression) && (ta_is(token, "Boolean") || ta_is(token, "Number") || ta_is(token, "BigInt") || ta_is(token, "String")) &&
        reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], "(") &&
        !ta_local(body, token.text) && !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX)
        return ta_read_builtin(reader, body, expression);
    if (body->original_intrinsics && ta_is(token, "Math") && !ta_local(body, token.text) &&
        !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX &&
        reader->source->count - reader->position >= 4 &&
        ta_is(reader->source->tokens[reader->position + 1], ".") && ta_is(reader->source->tokens[reader->position + 3], "(")) {
        unsigned method = ta_math_method(reader->source->tokens[reader->position + 2]);
        if (method < sizeof ta_math_methods / sizeof ta_math_methods[0]) {
            expression->operators[expression->count++] = (ta_operator){.kind = TA_MATH_CALL,
                .base = expression->depth, .function = method};
            reader->position += 4;
            return true;
        }
    }
    if (token.kind == TA_LITERAL_STRING) {
        if (!ta_emit_string(reader, body, token)) return false;
        expression->types[expression->depth++] = TA_STRING;
        expression->wants_operand = false;
    } else if (ta_bigint_token(token)) {
        if (!ta_emit_bigint(reader, body, token.text)) return false;
        expression->types[expression->depth++] = TA_BIGINT;
        expression->wants_operand = false;
    } else if (token.kind == TA_LITERAL_NUMBER) {
        double value;
        if (!ta_parse_number(token.text, TA_NUMBER_SOURCE, &value)) return ta_early_error(reader, "invalid numeric literal");
        ta_write_byte(&body->writer, TA_OP_F64_CONST);
        ta_write_double(&body->writer, value);
        expression->types[expression->depth++] = TA_NUMBER;
        expression->wants_operand = false;
    } else if (ta_is(token, "true") || ta_is(token, "false") || ta_is(token, "null")) {
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, ta_is(token, "true"));
        expression->types[expression->depth++] = ta_is(token, "null") ? TA_NULL : TA_BOOLEAN;
        expression->wants_operand = false;
    } else if (ta_is(token, "await") && ta_awaits(body)) {
        if (!ta_await_operand(reader, expression)) return false;
        /* await (27.7.5.3): the generator's yield, which the promise driver answers when the
         * awaited promise settles; a UnaryExpression. */
        expression->operators[expression->count++] = (ta_operator){.kind = TA_YIELD_EXPRESSION, .precedence = 11, .function = 1};
    } else if (ta_is(token, "yield")) {
        /* Outside a generator, yield is a reserved word of strict code (13.1.1). */
        if (!ta_generator_body(body)) return ta_early_error(reader, "yield is reserved in strict code");
        if (ta_async_body(body) || (expression->count != 0 &&
            expression->operators[expression->count - 1].kind >= TA_UNARY &&
            expression->operators[expression->count - 1].kind != TA_ALTERNATE &&
            expression->operators[expression->count - 1].kind != TA_YIELD_EXPRESSION &&
            expression->operators[expression->count - 1].kind != TA_ARRAY_WRITE))
            return ta_error(reader, "yield must start a generator expression"); /* an AssignmentExpression */
        ++reader->position;
        /* yield* delegates (15.5.5); a yield with nothing after it on its line yields undefined. */
        bool delegate = ta_is(ta_peek(reader), "*") && !ta_line_break(reader);
        if (delegate && !body->generator) return ta_error(reader, "yield* needs a generator object");
        ta_token next = ta_peek(reader);
        bool bare = !delegate && (reader->position == reader->source->count || ta_line_break(reader) ||
            ta_is(next, ";") || ta_is(next, "}") || ta_is(next, ")") || ta_is(next, "]") || ta_is(next, ",") || ta_is(next, ":"));
        if (bare && !body->generator) return ta_error(reader, "yield needs a number on the same line");
        if (bare && ta_is(next, "*")) return ta_error(reader, "yield* needs its * on the yield's line");
        if (!delegate) --reader->position;
        /* A host generator's yield where a return or throw must run code resumes inside a block
         * that carries the number out (ta_host_yield). */
        bool guarded = !body->generator && (body->cleanup != NULL || body->catches != 0);
        if (guarded) {
            ta_write_byte(&body->writer, TA_OP_BLOCK);
            ta_write_byte(&body->writer, TA_NUMBER);
            ++body->labels;
        }
        expression->operators[expression->count++] = (ta_operator){.kind = TA_YIELD_EXPRESSION, .opcode = guarded,
                                                                   .has_object = delegate};
        if (bare) {
            expression->types[expression->depth++] = TA_VOID;
            expression->wants_operand = false;
        }
    } else if (ta_is(token, "-") || ta_is(token, "~") || ta_is(token, "!") || ta_is(token, "+") || ta_is(token, "void") || ta_is(token, "(")) {
        expression->operators[expression->count++] = (ta_operator){
            .kind = ta_is(token, "(") ? TA_GROUP : ta_is(token, "void") ? TA_VOID_EXPRESSION :
                ta_is(token, "+") ? TA_NUMERIC_PLUS : TA_UNARY,
            .opcode = ta_is(token, "!") ? TA_OP_I32_EQZ : ta_is(token, "~") ? TA_BITWISE_NOT : TA_OP_F64_NEG,
            .precedence = 11, .base = expression->depth,
        };
    } else if (token.kind == TA_LITERAL_REGEX) {
        if (body->program->regex_objects) {
            ta_regex_request request;
            if (!ta_regex_literal(token.text, &request)) return ta_error(reader, "unsupported regexp flags");
            ta_compiled_pattern *pattern = ta_pattern_at(body->program, request);
            if (!pattern) return ta_error(reader, "missing compiled regexp");
            ++reader->position;
            ta_integer(&body->writer, pattern->descriptor);
            ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_NEW);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        return ta_match_argument(reader, body, expression);
    } else if ((ta_is(token, "Date") || ta_is(token, "JSON") || ta_is(token, "Reflect")) && ta_lowered_builtin(reader) &&
               ta_local(body, token.text) == NULL &&
               ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX) {
        return ta_read_builtin(reader, body, expression);
    } else if (token.kind == TA_WORD && token.text.length != 0) {
        ta_binding *local = ta_local(body, token.text);
        /* String(value) reaches its guest conversion only where the program names String (lower-protocol.c). */
        if (!local && token.text.length == 6 && ta_is(token, "String")) body->program->names_string = true;
        if (local != NULL) {
            if (local->worker) {
                if (ta_pending_construct(expression) || reader->position + 1 >= reader->source->count ||
                    !ta_is(reader->source->tokens[reader->position + 1], "(")) {
                    body->retry_private = true;
                    return false;
                }
                expression->operators[expression->count++] = (ta_operator){.kind = TA_PRIVATE_CALL,
                    .base = expression->depth, .function = local->worker - 1u, .saved_slot = local->slot,
                    .code_start = body->writer.output->length};
                reader->position += 2;
                return true;
            }
            if (local->targets.first && reader->position + 1 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 1], "(") && !ta_spread_arguments(&(ta_reader){
                    reader->compilation, reader->source, reader->source_index, reader->position + 2})) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_FUNCTION_CALL,
                    .base = expression->depth, .function = local->targets.first - 1u, .targets = local->targets,
                    .saved_slot = local->slot, .code_start = body->writer.output->length};
                reader->position += 2;
                return true;
            }
            if (local->shape || local->host_layout || local->global) {
                expression->host_layout = local->global ? ta_host_layout(reader, (ta_bytes){0}, local->name) : local->host_layout;
                expression->shape = local->shape;
                expression->shape_field = reader->position + 2;
            }
            ta_get_binding(body, local);
            expression->types[expression->depth++] = local->type;
            expression->wants_operand = false;
        } else {
            uint32_t function = ta_callable(body->program, reader->source_index, token.text);
            if (function == UINT32_MAX) {
                uint8_t type = TA_NUMBER;
                if (ta_is(token, "NaN")) ta_number_constant(&body->writer, ta_binary64_nan());
                else if (ta_is(token, "Infinity")) ta_number_constant(&body->writer, ta_binary64_infinity());
                else if (ta_is(token, "undefined")) type = TA_VOID;
                else if (ta_is(token, "this")) { ta_box_value(body, TA_VOID); type = TA_DYNAMIC; }
                else if (ta_is(token, "__namespace__") && body->program->namespace_target[reader->source_index]) {
                    if (!ta_lower_module_namespace(reader, body)) return false;
                    type = TA_DYNAMIC;
                } else {
                    if (!token.identifier) return ta_error(reader, "unsupported expression");
                    if (ta_global_type(token) >= 0 && !ta_is(token, "globalThis"))
                        return ta_error(reader, "first-class access to this global is not implemented");
                    if (!ta_global_read(reader, body, token, true)) return false;
                    expression->shape = NULL;
                    expression->host_layout = ta_host_layout(reader, (ta_bytes){0}, token.text);
                    expression->shape_field = reader->position + 2;
                    type = TA_DYNAMIC;
                }
                expression->types[expression->depth++] = type;
                expression->wants_operand = false;
                ++reader->position;
                return true;
            }
            ++reader->position;
            if (body->program->functions[function].arguments_main)
                return ta_error(reader, "this entry point is called only by the embedder");
            /* A generator's call runs its generic entry, whose frame the generator object keeps. */
            if (ta_pending_construct(expression) || !ta_is(ta_peek(reader), "(") || body->generic_source ||
                body->program->functions[function].generator ||
                ta_spread_arguments(&(ta_reader){reader->compilation, reader->source, reader->source_index, reader->position + 1})) {
                if (!ta_address_definition(body->program, function)) body->writer.failed = true;
                ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + function);
                if (body->program->linked) {
                    /* A linked image's functions are always heap objects (d-linked-images). */
                    ta_integer(&body->writer, 0);
                    ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_NEW);
                }
                expression->types[expression->depth++] = TA_FUNCTION;
                expression->wants_operand = false;
                return true;
            }
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_FUNCTION_CALL, .base = expression->depth, .function = function,
                .code_start = body->writer.output->length,
            };
        }
    } else {
        return ta_error(reader, "expected a scalar expression");
    }
    ++reader->position;
    return true;
}

static bool ta_pending_consequent(const ta_expression *expression)
{
    for (uint32_t index = 0; index < expression->count; ++index)
        if (expression->operators[index].kind == TA_CONSEQUENT) return true;
    return false;
}

static bool ta_has_group(const ta_expression *expression)
{
    for (uint32_t index = 0; index < expression->count; ++index)
        if (expression->operators[index].kind <= TA_ARRAY_INDEX) return true;
    return false;
}

static bool ta_conditional(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (ta_take(reader, "?")) {
        /* Binary operators bind tighter. An enclosing yield or alternate
         * waits until this whole conditional has produced its value. */
        while (expression->count != 0 && expression->operators[expression->count - 1].precedence != 0 &&
               expression->operators[expression->count - 1].kind >= TA_UNARY)
            if (!ta_reduce(reader, body, expression)) return false;
        if (expression->depth == 0 || !ta_truth(reader, body, expression->types[--expression->depth])) return false;
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_operator marker = {.kind = TA_CONSEQUENT, .base = expression->depth,
                              .code_start = body->writer.output->length};
        ta_write_byte(&body->writer, TA_VOID);
        ++body->labels;
        expression->operators[expression->count++] = marker;
    } else {
        ++reader->position; /* colon */
        if (!ta_flush(reader, body, expression)) return false;
        if (expression->count == 0) return ta_error(reader, "unexpected conditional separator");
        ta_operator *marker = &expression->operators[expression->count - 1];
        if (marker->kind != TA_CONSEQUENT || expression->depth != marker->base + 1)
            return ta_early_error(reader, "conditional needs a consequent");
        marker->kind = TA_ALTERNATE;
        marker->value_type = expression->types[--expression->depth];
        if (body->writer.failed) return false;
        body->writer.output->data[marker->code_start] = ta_wasm_type(marker->value_type);
        marker->branch_end = body->writer.output->length;
        ta_write_byte(&body->writer, TA_OP_ELSE);
    }
    expression->wants_operand = true;
    return true;
}

/* A prefix stays on the WASM stack while the next substitution evaluates.
 * Converting each result here preserves left-to-right ToString effects.
 * Adjacent lexical text chunks share one cooked image literal. */
static bool ta_template_part(ta_reader *reader, ta_body *body, ta_expression *expr, bool prefix)
{
    ta_token first = ta_peek(reader);
    while (ta_peek(reader).kind == TA_TEMPLATE_CHUNK) ++reader->position;
    ta_token delimiter = ta_peek(reader);
    if (delimiter.kind != TA_SUBSTITUTION_BEGIN && delimiter.kind != TA_TEMPLATE_END)
        return ta_error(reader, "expected a template delimiter");
    if (delimiter.offset > first.offset || (!prefix && delimiter.kind == TA_TEMPLATE_END)) {
        first.kind = TA_TEMPLATE_CHUNK;
        first.text.length = delimiter.offset - first.offset;
        if (!ta_emit_string(reader, body, first)) return false;
        if (prefix) ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
        prefix = true;
    }
    ++reader->position;
    if (delimiter.kind == TA_TEMPLATE_END) {
        expr->types[expr->depth++] = TA_STRING;
        expr->wants_operand = false;
    } else {
        expr->operators[expr->count++] = (ta_operator){.kind = TA_TEMPLATE_GROUP,
            .base = expr->depth, .value_type = prefix ? TA_STRING : 0};
        expr->wants_operand = true;
    }
    return true;
}

/* Member access belongs to the constructor target. The following
 * argument list, if present, belongs to new rather than to that member. */
static bool ta_begin_construct(ta_reader *reader, ta_body *body, ta_expression *expr, bool arguments)
{
    ta_operator *pending = &expr->operators[expr->count - 1];
    if (expr->depth != pending->base + 1) return ta_error(reader, "expected constructor expression");
    ta_box_value(body, expr->types[--expr->depth]);
    /* new C(args) evaluates C once and supplies it as both target and newTarget. */
    uint32_t target = ta_scratch_slot(body, TA_DYNAMIC);
    if (target == UINT32_MAX) return ta_error(reader, "constructor target exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, target);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, target);
    if (arguments) {
        ++reader->position;
        *pending = (ta_operator){.kind = TA_CONSTRUCT_CALL, .base = expr->depth,
            .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
        expr->wants_operand = true;
        if (ta_spread_arguments(reader)) return ta_spread_call(reader, body, expr);
    } else {
        for (unsigned i = 0; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
        ta_integer(&body->writer, 0);
        ta_call_definition(body, UINT32_MAX);
        --expr->count;
        expr->types[expr->depth++] = TA_DYNAMIC;
    }
    return true;
}

static bool ta_begin_optional(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    if (!expr->depth || expr->wants_operand) return ta_error(reader, "optional chain requires a receiver");
    if (expr->count + 1 >= TA_MAX_LOCALS) return ta_error(reader, "optional chain exceeds expression workspace");
    uint32_t base = expr->depth - 1, saved;
    ta_box_value(body, expr->types[base]);
    if (!ta_nullish_condition(reader, body, &saved)) return false;
    ta_write_byte(&body->writer, TA_OP_I32_EQZ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_operator guard = {.kind = TA_OPTIONAL_CHAIN, .base = base, .code_start = body->writer.output->length};
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    expr->types[base] = TA_DYNAMIC;
    expr->operators[expr->count++] = guard;
    return true;
}

static bool ta_finish_optional(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator guard = expr->operators[--expr->count];
    if (expr->depth != guard.base + 1 || expr->wants_operand || body->writer.failed)
        return ta_error(reader, "incomplete optional chain or exhausted code workspace");
    ta_operator *subject = ta_delete_subject(reader, expr, expr->count, reader->position);
    bool removed = subject && subject->function;
    if (removed) body->writer.output->data[guard.code_start] = TA_BOOLEAN;
    else ta_box_value(body, expr->types[guard.base]);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    if (body->argument_slot_count) {
        ta_box_value(body, TA_VOID);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[0]);
    }
    if (removed) ta_integer(&body->writer, 1);
    else ta_box_value(body, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
    expr->types[guard.base] = removed ? TA_BOOLEAN : TA_DYNAMIC;
    return true;
}

/* The callee on top becomes the target of a call whose arguments follow. A delayed member
 * reference keeps its receiver as the call's this. */
static bool ta_open_call(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    uint8_t callee = expression->types[--expression->depth];
    ta_box_value(body, callee);
    bool method = expression->reference_call == reader->position;
    if (method) {
        uint32_t saved = ta_scratch_slot(body, TA_DYNAMIC);
        if (saved == UINT32_MAX) return ta_error(reader, "method call exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[0]);
        ta_box_value(body, TA_VOID);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[0]);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
        expression->reference_call = 0;
    }
    expression->operators[expression->count++] = (ta_operator){.kind = TA_METHOD_CALL, .base = expression->depth,
        .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC, .bare_call = !method};
    expression->wants_operand = true;
    return !ta_spread_arguments(reader) || ta_spread_call(reader, body, expression);
}

/* Tagged templates (ECMA-262, 13.3.11). Each site's template object lives in a hidden module
 * binding that inventory allocates, so that one site gives one object (13.2.8.4) however often
 * its function is lowered. A site is a template that follows a token an operand can end with;
 * lowering decides which of them are calls. */
static const ta_bytes ta_site_name = {(const uint8_t *)"#template", 9};

static bool ta_site_follows(ta_token previous)
{
    static const char *const operators[] = {"return", "typeof", "void", "delete", "throw", "case", "yield", "await",
                                            "in", "of", "instanceof", "new", "else", "do", "extends"};
    if (previous.kind == TA_WORD) {
        for (size_t i = 0; i < sizeof operators / sizeof operators[0]; ++i)
            if (!previous.identifier && ta_is(previous, operators[i])) return false;
        return true;
    }
    return previous.kind == TA_LITERAL_NUMBER || previous.kind == TA_LITERAL_STRING || previous.kind == TA_LITERAL_REGEX ||
           previous.kind == TA_TEMPLATE_END || ta_is(previous, ")") || ta_is(previous, "]") || ta_is(previous, "}");
}

/* The token that ends the substitution opened at position. */
static uint32_t ta_substitution_end(const ta_tokens *source, uint32_t position)
{
    unsigned depth = 0;
    for (; position < source->count; ++position) {
        uint32_t kind = source->tokens[position].kind;
        if (kind == TA_SUBSTITUTION_BEGIN) ++depth;
        else if (kind == TA_SUBSTITUTION_END && --depth == 0) return position;
    }
    return position;
}

/* The next delimiter of the template whose text resumes after position. */
static uint32_t ta_template_delimiter(const ta_tokens *source, uint32_t position)
{
    while (position < source->count && source->tokens[position].kind == TA_TEMPLATE_CHUNK) ++position;
    return position;
}

bool ta_template_sites(ta_compilation *compilation, ta_program *program)
{
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        const ta_tokens *source = program->sources[index];
        for (uint32_t site = 1; site < source->count; ++site) {
            if (source->tokens[site].kind != TA_TEMPLATE_BEGIN || !ta_site_follows(source->tokens[site - 1])) continue;
            uint32_t arguments = 1;
            for (uint32_t at = ta_template_delimiter(source, site + 1);
                 at < source->count && source->tokens[at].kind == TA_SUBSTITUTION_BEGIN;
                 at = ta_template_delimiter(source, ta_substitution_end(source, at) + 1))
                ++arguments;
            /* Object.defineProperty takes three while the template object is built. */
            if (arguments < 3) arguments = 3;
            if (compilation->supplied_arguments < arguments) compilation->supplied_arguments = arguments;
            ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
            if (!binding) {
                ta_reader at = {compilation, source, index, site};
                return ta_error(&at, "template sites exceed workspace");
            }
            *binding = (ta_module_binding){.name = ta_site_name, .source = index, .index = program->binding_count++,
                .begin = site, .end = site, .type = TA_DYNAMIC, .bits = ta_tag_prefix(TA_VOID), .writable = true, .hoisted = true};
            if (program->last_binding) program->last_binding->next = binding;
            else program->bindings = binding;
            program->last_binding = binding;
        }
    }
    return true;
}

static const ta_module_binding *ta_site_binding(const ta_program *program, uint32_t source, uint32_t site)
{
    for (const ta_module_binding *b = program->bindings; b; b = b->next)
        if (b->source == source && b->begin == site && ta_equal(b->name, ta_site_name)) return b;
    return NULL;
}

/* The source text of a template part: from the end of one delimiter to the start of the next. */
static ta_bytes ta_template_text(const ta_reader *reader, uint32_t opening, uint32_t closing)
{
    const ta_tokens *source = reader->source;
    ta_token first = source->tokens[opening];
    uint32_t start = first.offset + (uint32_t)first.text.length, end = source->tokens[closing].offset;
    ta_tinyscript_bytes text = reader->compilation->sources[reader->source_index].text;
    return (ta_bytes){text.data + start, end - start};
}

/* One element of the strings or raw array: the cooked string, undefined where an escape is
 * not valid (13.2.8.6), or the raw text with its line terminators normalized (12.9.6). */
static bool ta_template_element(ta_reader *reader, ta_body *body, ta_bytes text, bool raw)
{
    ta_token literal = {.kind = TA_TEMPLATE_CHUNK, .text = text};
    if (raw) {
        uint8_t *normal = text.length ? ta_allocate(body->program->scratch, text.length, 1) : NULL;
        if (text.length && !normal) return ta_error(reader, "template exceeds compiler workspace");
        size_t length = 0;
        for (size_t i = 0; i < text.length; ++i) {
            if (text.data[i] == '\r' && i + 1 < text.length && text.data[i + 1] == '\n') continue;
            normal[length++] = text.data[i] == '\r' ? '\n' : text.data[i];
        }
        literal = (ta_token){.kind = TA_LITERAL_REGEX, .text = {normal, length}};
    } else {
        ta_buffer *data = &body->program->data;
        ta_buffer probe = {data->data + data->length, data->capacity - data->length, 0};
        if (!ta_template_decode(text, &probe)) {
            ta_box_value(body, TA_VOID);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
            return true;
        }
    }
    if (!ta_emit_string(reader, body, literal)) return false;
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
    return true;
}

/* A built-in function as the target of a call with no receiver. */
static bool ta_builtin_target(ta_reader *reader, ta_body *body, const char *path)
{
    ta_box_value(body, TA_VOID);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text(path)})) return false;
    ta_call_intrinsic(body, TA_INTRINSIC_BUILTIN_FUNCTION);
    return true;
}

/* Calls the target below argc arguments and drops the result. */
static void ta_builtin_call(ta_body *body, uint32_t argc)
{
    for (uint32_t i = argc; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, argc);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_write_byte(&body->writer, TA_OP_DROP);
}

/* Builds one array of the site's strings, cooked or raw, from the template at site. */
static bool ta_template_array(ta_reader *reader, ta_body *body, uint32_t site, bool raw)
{
    const ta_tokens *source = reader->source;
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    uint32_t opening = site;
    for (;;) {
        uint32_t closing = ta_template_delimiter(source, opening + 1);
        if (closing >= source->count) return ta_error(reader, "unterminated template");
        if (!ta_template_element(reader, body, ta_template_text(reader, opening, closing), raw)) return false;
        if (source->tokens[closing].kind != TA_SUBSTITUTION_BEGIN) break;
        opening = ta_substitution_end(source, closing);
        if (opening >= source->count) return ta_error(reader, "unterminated template substitution");
    }
    ta_box_value(body, TA_ARRAY);
    return true;
}

/* GetTemplateObject (13.2.8.4): the strings array, frozen, with its frozen raw array as a
 * non-enumerable, non-writable raw property, made at the site's first evaluation. */
static bool ta_template_object(ta_reader *reader, ta_body *body, uint32_t site)
{
    const ta_module_binding *binding = ta_site_binding(body->program, reader->source_index, site);
    if (!binding) return ta_error(reader, "tagged template site has no binding");
    if (!ta_argument_locals(reader, body, 2)) return false;
    uint32_t strings = body->argument_slots[0], raw = body->argument_slots[1];
    ta_writer *writer = &body->writer;
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, binding->index);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(writer, TA_OP_I64_EQ);
    ta_open_label(body, TA_OP_IF);
    if (!ta_template_array(reader, body, site, false)) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_SET, strings);
    if (!ta_template_array(reader, body, site, true)) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_SET, raw);
    if (!ta_builtin_target(reader, body, "Object.freeze")) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, raw);
    ta_builtin_call(body, 1);
    if (!ta_builtin_target(reader, body, "Object.defineProperty")) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, strings);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text("raw")})) return false;
    ta_box_value(body, TA_STRING);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text("value")})) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, raw);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_FROM_FIELD);
    ta_box_value(body, TA_RECORD);
    ta_builtin_call(body, 3);
    if (!ta_builtin_target(reader, body, "Object.freeze")) return false;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, strings);
    ta_builtin_call(body, 1);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, strings);
    ta_index_instruction(writer, TA_OP_GLOBAL_SET, binding->index);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, strings);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, raw);
    ta_close_label(body);
    ta_index_instruction(writer, TA_OP_GLOBAL_GET, binding->index);
    return true;
}

/* Commits the argument just evaluated, then opens the next substitution or, at the template's
 * end, makes the call. The reader is on the delimiter before the next part of the text. */
static bool ta_tagged_part(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    if (!ta_object_argument(reader, body, expr)) return false;
    ++expr->operators[expr->count - 1].commas;
    expr->wants_operand = true;
    reader->position = ta_template_delimiter(reader->source, reader->position + 1);
    if (reader->position >= reader->source->count) return ta_error(reader, "unterminated template");
    if (ta_peek(reader).kind == TA_SUBSTITUTION_BEGIN) {
        ++reader->position;
        return true;
    }
    return ta_close_expression(reader, body, expr);
}

static bool ta_tagged_call(const ta_operator *marker)
{
    return marker->kind == TA_METHOD_CALL && marker->branch_end != 0;
}

/* Whether the tag before the template at site ends an optional chain, which
 * may not tag a template (ECMA-262 13.3.1.1). A parenthesized chain may. */
static bool ta_optional_tag(const ta_tokens *source, uint32_t site)
{
    bool operand = true; /* A name or a bracketed group may end here, not only an accessor. */
    for (uint32_t i = site; i > 0;) {
        ta_token token = source->tokens[--i];
        if (ta_is(token, "?.")) return true;
        if (ta_is(token, ".")) operand = true;
        else if (!operand) return false; /* The chain began at the name after this token. */
        else if (ta_is(token, ")") || ta_is(token, "]")) {
            for (uint32_t depth = 1; depth && i > 0;) {
                ta_token inner = source->tokens[--i];
                if (ta_is(inner, ")") || ta_is(inner, "]")) ++depth;
                else if (ta_is(inner, "(") || ta_is(inner, "[")) --depth;
            }
        } else if (token.kind == TA_WORD) operand = false;
        else return false;
    }
    return false;
}

/* The template at the reader's position is the call whose marker is on top: the template object
 * is its first argument, then each substitution in turn. */
static bool ta_begin_tagged(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    uint32_t site = reader->position;
    if (ta_optional_tag(reader->source, site)) return ta_early_error(reader, "an optional chain cannot tag a template");
    ta_operator *call = &expr->operators[expr->count - 1];
    call->branch_end = site + 1; /* A tagged call keeps its template's token, one-based. */
    if (!ta_template_object(reader, body, site)) return false;
    expr->types[expr->depth++] = TA_DYNAMIC;
    expr->wants_operand = false;
    reader->position = site;
    return ta_tagged_part(reader, body, expr);
}

uint8_t ta_compile_expression(ta_reader *reader, ta_body *body)
{
    ta_expression expression = {.wants_operand = true};
    while (reader->position < reader->source->count) {
        if (expression.count >= TA_MAX_LOCALS || expression.depth >= TA_MAX_LOCALS) {
            ta_error(reader, "expression exceeds the workspace limit");
            return 0;
        }
        ta_token token = ta_peek(reader);
        bool new_target = !expression.wants_operand && ta_pending_construct(&expression);
        bool optional_name = false;
        if (ta_is(token, "?.")) {
            if (new_target) { ta_early_error(reader, "cannot use an optional chain as a constructor"); return 0; }
            if (!ta_begin_optional(reader, body, &expression)) return 0;
            ++reader->position;
            token = ta_peek(reader);
            if (!ta_is(token, "[") && !ta_is(token, "(")) {
                if (token.kind != TA_WORD) { ta_error(reader, "expected optional property or call"); return 0; }
                optional_name = true;
            }
        } else if (expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN &&
                   !ta_is(token, ".") && !ta_is(token, "[") && !ta_is(token, "(")) {
            if (!ta_finish_optional(reader, body, &expression)) return 0;
            continue;
        }
        if (new_target && !ta_is(token, ".") && !ta_is(token, "[") && token.kind != TA_TEMPLATE_BEGIN) {
            if (!ta_begin_construct(reader, body, &expression, ta_is(token, "("))) return 0;
            continue;
        }
        if (token.kind == TA_ASSERTION) {
            /* "a + b as T * c" groups as "(a + b) * c". The type carries
             * no runtime guarantee, but its operator closes pending
             * operations at relational precedence and above. */
            if (expression.wants_operand) { ta_error(reader, "missing asserted value"); return 0; }
            while (expression.count && expression.operators[expression.count - 1].kind >= TA_UNARY &&
                   expression.operators[expression.count - 1].precedence >= 7)
                if (!ta_reduce(reader, body, &expression)) return 0;
            ++reader->position;
            continue;
        }
        if (ta_is(token, "{") && !expression.wants_operand) {
            uint32_t group = expression.count;
            while (group && expression.operators[group - 1].precedence) --group;
            if (group && expression.operators[group - 1].kind == TA_CLASS_HERITAGE &&
                expression.operators[group - 1].code_start == token.offset) {
                if (!ta_flush(reader, body, &expression)) return 0;
                ta_operator *marker = &expression.operators[group - 1];
                if (expression.depth != marker->base + 1) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_reader ctor = *reader;
                if (!ta_emit_closure(&ctor, body, marker->commas)) return 0;
                ta_call_intrinsic(body, TA_INTRINSIC_CLASS_EXTENDS);
                if (!ta_class_runtime_name(reader, body, (uint32_t)marker->branch_end)) return 0;
                marker->kind = TA_CLASS_LITERAL;
                expression.wants_operand = true;
                ++reader->position;
                continue;
            }
        }
        bool has_group = ta_has_group(&expression);
        if (token.kind == TA_TEMPLATE_BEGIN) {
            if (!expression.wants_operand) {
                if (!ta_open_call(reader, body, &expression) || !ta_begin_tagged(reader, body, &expression)) return 0;
                continue;
            }
            ++reader->position;
            if (!ta_template_part(reader, body, &expression, false)) return 0;
            continue;
        }
        if (token.kind == TA_SUBSTITUTION_END) {
            if (!ta_flush(reader, body, &expression) || !expression.count) return 0;
            if (ta_tagged_call(&expression.operators[expression.count - 1])) {
                if (!ta_tagged_part(reader, body, &expression)) return 0;
                continue;
            }
            ta_operator marker = expression.operators[--expression.count];
            if (marker.kind != TA_TEMPLATE_GROUP || expression.depth != marker.base + 1) {
                ta_error(reader, "expected one template substitution");
                return 0;
            }
            uint8_t type = expression.types[--expression.depth];
            if (type != TA_STRING) {
                ta_box_value(body, type);
                ta_call_intrinsic(body, TA_INTRINSIC_STRING_COERCE);
            }
            if (marker.value_type == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
            ++reader->position;
            if (!ta_template_part(reader, body, &expression, true)) return 0;
            continue;
        }
        if (expression.count && expression.operators[expression.count - 1].kind == TA_CLASS_LITERAL &&
            expression.operators[expression.count - 1].opcode == TA_LITERAL_NAME) {
            if (!ta_class_element(reader, body, &expression)) return 0;
            continue;
        }
        if (expression.count && expression.operators[expression.count - 1].kind == TA_OBJECT_LITERAL &&
            expression.operators[expression.count - 1].opcode == TA_LITERAL_NAME) {
            if (!ta_literal_name(reader, body, &expression)) return 0;
            continue;
        }
        if (expression.wants_operand && ta_assignment_pattern_at(reader)) {
            uint8_t type = ta_assign_pattern(reader, body);
            if (!type) return 0;
            expression.types[expression.depth++] = type;
            expression.wants_operand = false;
            continue;
        }
        if (expression.wants_operand && ta_take(reader, "{")) {
            /* Collect known own-key names while operands still follow normal
             * expression evaluation, including calls and suspension. */
            uint32_t descriptor = 0;
            unsigned fields = ta_literal_layout(reader, body, &descriptor);
            if (reader->compilation->status != TA_TINYSCRIPT_OK) return 0;
            if (fields) ta_integer(&body->writer, descriptor);
            expression.operators[expression.count++] = (ta_operator){.kind = TA_OBJECT_LITERAL, .base = expression.depth, .function = fields};
            continue;
        }
        if (ta_take(reader, "[")) {
            ta_operator marker = {.kind = TA_ARRAY_LITERAL};
            if (expression.wants_operand) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
            else {
                if (expression.depth == 0) return 0;
                marker.kind = TA_ARRAY_INDEX;
                marker.value_type = expression.types[--expression.depth];
                marker.code_start = body->writer.output->length;
            }
            marker.base = expression.depth;
            expression.operators[expression.count++] = marker;
            expression.wants_operand = true;
            continue;
        }
        if ((ta_is(token, "]") || ta_is(token, ",") || ta_is(token, "}")) && has_group) {
            if (!ta_flush(reader, body, &expression) || expression.count == 0) return 0;
            uint8_t kind = expression.operators[expression.count - 1].kind;
            if (kind == TA_SUPER_KEY) {
                ta_operator marker = expression.operators[--expression.count];
                if (!ta_expect(reader, "]") || expression.depth != marker.base + 1) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
                if (!ta_super_get(reader, body, &expression)) return 0;
                continue;
            }
            if (kind == TA_CLASS_LITERAL) {
                ta_operator *marker = &expression.operators[expression.count - 1];
                if (expression.depth != marker->base + 1 || !ta_expect(reader, "]")) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
                if (!ta_class_method(reader, body, marker)) return 0;
                expression.wants_operand = true;
                continue;
            }
            if (kind == TA_OBJECT_LITERAL) {
                if (!ta_literal_delimiter(reader, body, &expression)) return 0;
                continue;
            }
            if (kind == TA_ARRAY_LITERAL || kind == TA_ARRAY_INDEX) {
                if (!ta_array_delimiter(reader, body, &expression)) return 0;
                continue;
            }
            if (ta_is(token, "]")) { ta_error(reader, "unexpected closing bracket"); return 0; }
        }
        if (expression.wants_operand && ta_is(token, "...") && expression.count &&
            expression.operators[expression.count - 1].kind == TA_ARRAY_LITERAL &&
            expression.depth == expression.operators[expression.count - 1].base && !expression.operators[expression.count - 1].opcode) {
            expression.operators[expression.count - 1].opcode = 1; /* A spread element; ta_array_delimiter spreads it. */
            ++reader->position;
            continue;
        }
        if (ta_is(token, ")") && has_group) {
            if (!ta_close_expression(reader, body, &expression)) return 0;
        } else if (expression.wants_operand) {
            if (!ta_operand(reader, body, &expression)) return 0;
        } else if (ta_take(reader, "(")) {
            if (!ta_open_call(reader, body, &expression)) return 0;
        } else if (optional_name || ta_take(reader, ".")) {
            uint8_t receiver = expression.depth ? expression.types[expression.depth - 1] : 0;
            ta_token named = ta_peek(reader); /* A member of the wider visitor links it (lower-protocol.c). */
            if (!body->library && named.text.length < 32 && (TA_WIDE_VISITOR_LENGTHS >> named.text.length & 1u))
                for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k)
                    if (ta_is(named, ta_wide_visitor_names[k])) {
                        body->program->extended_visitors = true;
                        body->program->wide_named |= UINT64_C(1) << k;
                    }
            ta_operator *deletion = ta_delete_subject(reader, &expression, expression.count, reader->position + 1);
            if (ta_private_identifier(named)) { /* o.#x: o[the name's private symbol] (lower-literal.c). */
                const ta_binding *name = ta_local(body, named.text);
                if (deletion) { ta_early_error(reader, "a private member cannot be deleted"); return 0; }
                if (!name) { ta_early_error(reader, "undeclared private name"); return 0; }
                if (expression.depth == 0) return 0;
                ta_operator marker = {.kind = TA_ARRAY_INDEX, .opcode = 1, .value_type = expression.types[--expression.depth],
                    .code_start = body->writer.output->length, .base = expression.depth};
                expression.operators[expression.count++] = marker;
                ta_get_binding(body, name);
                expression.types[expression.depth++] = TA_DYNAMIC;
                expression.wants_operand = false;
                if (!ta_array_delimiter(reader, body, &expression)) return 0;
                continue;
            }
            if (deletion) {
                ta_box_value(body, receiver);
                if (!ta_emit_string(reader, body, ta_peek(reader))) return 0;
                ta_box_value(body, TA_STRING);
                ta_integer(&body->writer, deletion->opcode);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_DELETE);
                deletion->function = 1;
                ++reader->position;
                expression.types[expression.depth - 1] = TA_BOOLEAN;
                continue;
            }
            uint32_t delayed = ta_delayed_call(reader, &expression, expression.count, reader->position + 1);
            if (delayed) {
                if (!ta_argument_locals(reader, body, 1)) return 0;
                ta_box_value(body, receiver);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, body->argument_slots[0]);
                if (!ta_emit_string(reader, body, ta_peek(reader))) return 0;
                ta_call_intrinsic(body, TA_INTRINSIC_VALUE_READ_FIELD);
                ++reader->position;
                expression.types[expression.depth - 1] = TA_DYNAMIC;
                expression.reference_call = delayed;
                continue;
            }
            if (!new_target && (receiver == TA_ARRAY || receiver == TA_DYNAMIC) && reader->position + 1 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 1], "(")) {
                ta_token field = ta_peek(reader);
                uint32_t method = 0;
                while (method < TA_ARRAY_VISITORS && !ta_is(field, ta_array_visitors[method].name)) ++method;
                bool concat = ta_is(field, "concat");
                if (method < TA_ARRAY_VISITORS || concat) {
                    reader->position += 2;
                    ta_box_value(body, receiver);
                    if (!ta_duplicate_receiver(reader, body) || !ta_emit_string(reader, body, field)) return 0;
                    ta_box_value(body, TA_STRING);
                    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_LOOKUP_METHOD);
                    uint32_t kept = body->program->arity < 2 ? 2 : body->program->arity;
                    expression.operators[expression.count++] = (ta_operator){.kind = concat ? TA_CONCAT_CALL : TA_VISITOR_CALL,
                        .base = --expression.depth, .saved_slot = reader->position, .opcode = concat ? 0 : (uint8_t)kept, .function = method, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                    continue;
                }
            }
            bool builtin_object = ta_collection_type(receiver) || ta_weak_collection_type(receiver) || receiver == TA_WEAK_REF;
            ta_token follow = reader->position + 1 < reader->source->count ? reader->source->tokens[reader->position + 1] : (ta_token){0};
            bool next_call = !new_target && ta_is(follow, "(");
            bool tagged = follow.kind == TA_TEMPLATE_BEGIN; /* new a.b`x` constructs what a.b`x` returns. */
            uint8_t opcode = 0;
            bool assignment = ta_assignment_opcode(follow, &opcode);
            if (assignment && expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN) {
                ta_early_error(reader, "optional chain is not an assignment target");
                return 0;
            }
            if (receiver == TA_STRING && next_call) {
                unsigned method = 0;
                for (unsigned i = 0; i < sizeof ta_builtin_members / sizeof ta_builtin_members[0]; ++i) {
                    if (ta_builtin_members[i].owner == TA_STRING && ta_is(ta_peek(reader), ta_builtin_members[i].name)) {
                        method = ta_builtin_members[i].intrinsic;
                        break;
                    }
                }
                if (method && ta_intrinsics[method].native) {
                    reader->position += 2;
                    ta_box_value(body, receiver);
                    if (!ta_duplicate_receiver(reader, body)) return 0;
                    ta_integer(&body->writer, method);
                    ta_call_intrinsic(body, TA_INTRINSIC_BUILTIN_OVERRIDE);
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_BUILTIN_CALL,
                        .function = method, .base = --expression.depth, .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                    continue;
                }
            }
            bool string_field = receiver == TA_STRING && (!ta_is(ta_peek(reader), "length") ||
                (reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], "=")));
            bool builtin_field = builtin_object && !(ta_collection_type(receiver) && ta_is(ta_peek(reader), "size"));
            bool iterator_field = receiver == TA_ITERATOR || (ta_collection_type(receiver) &&
                (ta_is(ta_peek(reader), "keys") || ta_is(ta_peek(reader), "values") || ta_is(ta_peek(reader), "entries")));
            bool array_field = receiver == TA_ARRAY && !ta_is(ta_peek(reader), "length");
            /* A collection's member with no intrinsic (forEach, union) is an ordinary method call. */
            bool collection_method = next_call && (ta_collection_type(receiver) || ta_weak_collection_type(receiver)) &&
                !ta_is(ta_peek(reader), "size") && !ta_builtin_member_known(receiver, ta_peek(reader));
            if (opcode || collection_method || receiver == TA_RECORD || receiver == TA_DYNAMIC || receiver == TA_FUNCTION || receiver == TA_SYMBOL || receiver == TA_BOOLEAN || receiver == TA_NUMBER || receiver == TA_BIGINT || receiver == TA_NULL || receiver == TA_VOID || array_field || string_field || iterator_field || (builtin_field && !next_call) ||
                ta_is(ta_peek(reader), "propertyIsEnumerable") || ta_is(ta_peek(reader), "hasOwnProperty") ||
                ta_is(ta_peek(reader), "isPrototypeOf") || (ta_object_type(receiver) && ta_is(ta_peek(reader), "valueOf")) ||
                ((builtin_object || receiver == TA_ITERATOR) && ta_is(ta_peek(reader), "toString"))) {
                ta_token field = ta_peek(reader);
                if (field.kind != TA_WORD) { ta_error(reader, "expected property name"); return 0; }
                ++reader->position;
                bool call = next_call || tagged;
                const ta_token *member = NULL;
                int32_t slot = -1;
                if (expression.shape_field == reader->position - 1) {
                    if (expression.shape)
                        slot = ta_shape_slot(body->program->sources[reader->source_index], expression.shape, field, &member);
                    int32_t supplied = ta_host_slot(expression.host_layout, field.text);
                    if (supplied >= 0) slot = supplied;
                }
                expression.host_layout = NULL;
                ta_member_update_operation update;
                ta_reader at_field = *reader;
                --at_field.position; /* The field ends the reference. */
                if (!call && !assignment && ta_update_operation(&at_field, &expression, &update)) {
                    if (reader->compilation->status != TA_TINYSCRIPT_OK) return 0;
                    ta_box_value(body, receiver);
                    if (!ta_emit_string(reader, body, field)) return 0;
                    ta_box_value(body, TA_STRING);
                    if (!ta_member_update(reader, body, update)) return 0;
                    if (update.result == TA_POSTFIX_UPDATE) ++reader->position;
                    expression.types[expression.depth - 1] = TA_DYNAMIC;
                    expression.host_layout = NULL;
                    continue;
                }
                if (!call && !assignment) {
                    if (slot >= 0 || (receiver != TA_RECORD && receiver != TA_DYNAMIC)) ta_box_value(body, receiver);
                    if (!ta_emit_string(reader, body, field)) return 0;
                    if (slot >= 0) {
                        ta_integer(&body->writer, (uint32_t)slot);
                        ta_call_intrinsic(body, TA_INTRINSIC_SHAPE_READ);
                    } else ta_call_intrinsic(body, receiver == TA_RECORD ? TA_INTRINSIC_OBJECT_READ_FIELD : TA_INTRINSIC_VALUE_READ_FIELD);
                    if (member && ta_is(ta_peek(reader), ".")) {
                        ta_reader declaration = *reader;
                        declaration.source = body->program->sources[reader->source_index];
                        expression.shape = ta_nested_shape(&declaration, member);
                        expression.shape_field = reader->position + 1;
                    }
                    expression.types[expression.depth - 1] = TA_DYNAMIC;
                    continue;
                }
                ta_box_value(body, receiver);
                if (slot >= 0 && assignment && !ta_logical_opcode(opcode)) {
                    uint32_t name, saved = 0;
                    if (!ta_intern_string(reader, body, field, &name, NULL)) return 0;
                    if (opcode) {
                        if (!ta_argument_locals(reader, body, 1)) return 0;
                        saved = body->argument_slots[0];
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
                    }
                    ta_integer(&body->writer, name);
                    ta_integer(&body->writer, (uint32_t)slot);
                    if (opcode) {
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
                        ta_box_value(body, TA_VOID);
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
                        ta_integer(&body->writer, name);
                        ta_integer(&body->writer, (uint32_t)slot);
                        ta_call_intrinsic(body, TA_INTRINSIC_SHAPE_READ);
                    }
                    ++reader->position;
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_ARRAY_WRITE, .opcode = opcode,
                        .function = TA_INTRINSIC_SHAPE_WRITE, .base = --expression.depth};
                    expression.wants_operand = true;
                    continue;
                }
                if (call && !ta_duplicate_receiver(reader, body)) return 0;
                if (!ta_emit_string(reader, body, field)) return 0;
                ta_box_value(body, TA_STRING);
                if (call) {
                    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
                    if (!tagged) ++reader->position;
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_METHOD_CALL,
                        .base = --expression.depth, .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                    if (!tagged && ta_spread_arguments(reader) && !ta_spread_call(reader, body, &expression)) return 0;
                    if (tagged && !ta_begin_tagged(reader, body, &expression)) return 0;
                } else {
                    ++reader->position;
                    ta_operator write = {.kind = TA_ARRAY_WRITE, .opcode = opcode,
                        .function = TA_INTRINSIC_PROPERTY_WRITE, .base = expression.depth - 1};
                    if (ta_logical_opcode(opcode)) {
                        if (!ta_logical_write_start(reader, body, &write)) return 0;
                    } else if (opcode && !ta_read_for_write(reader, body)) return 0;
                    --expression.depth;
                    expression.operators[expression.count++] = write;
                    expression.wants_operand = true;
                }
                continue;
            }
            if (receiver == TA_ARRAY) {
                if (!ta_expect(reader, "length")) return 0;
                if (ta_take(reader, "=")) {
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_ARRAY_WRITE,
                        .function = TA_INTRINSIC_ARRAY_SET_LENGTH, .base = --expression.depth};
                    expression.wants_operand = true;
                    continue;
                }
                ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_LENGTH);
                expression.types[expression.depth - 1] = TA_NUMBER;
                continue;
            }
            if (receiver == TA_WEAK_REF && ta_take(reader, "deref")) {
                if (!ta_expect(reader, "(")) return 0;
                expression.operators[expression.count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = --expression.depth,
                    .function = TA_INTRINSIC_WEAK_REF_DEREF, .value_type = TA_DYNAMIC};
                expression.wants_operand = true;
                continue;
            }
            if (ta_collection_type(receiver) || ta_weak_collection_type(receiver)) {
                if (!ta_builtin_member(reader, body, &expression)) return 0;
                continue;
            }
            if (receiver != TA_STRING || !ta_take(reader, "length")) {
                ta_error(reader, "unsupported member receiver");
                return 0;
            }
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
            ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
            expression.types[expression.depth - 1] = TA_NUMBER;
        } else if (ta_is(token, "?") || ta_is(token, ":")) {
            if (ta_is(token, ":") && !ta_pending_consequent(&expression)) break; /* c ? x = 1 : y */
            if (!ta_conditional(reader, body, &expression)) return 0;
        } else if (ta_is(token, ",") && has_group) {
            if (!ta_flush(reader, body, &expression)) return 0;
            ta_operator *marker = &expression.operators[expression.count - 1];
            if (marker->kind == TA_GROUP) {
                /* The comma operator in parentheses: the left operand's value is discarded (13.16). */
                if (expression.wants_operand || expression.depth != marker->base + 1) {
                    ta_error(reader, "expected an expression before the comma");
                    return 0;
                }
                if (expression.types[--expression.depth] != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
                ++marker->commas; /* A group with a comma holds a value, never a Reference. */
                ++reader->position;
                expression.wants_operand = true;
                continue;
            }
            if (marker->kind == TA_FUNCTION_CALL) ta_call_argument(body, &expression, marker);
            if (marker->kind == TA_OBJECT_CALL || marker->kind == TA_METHOD_CALL || marker->kind == TA_BUILTIN_CALL || marker->kind == TA_CONSTRUCT_CALL || marker->kind == TA_VISITOR_CALL || marker->kind == TA_CONCAT_CALL || marker->kind == TA_APPLY_CALL) {
                if (!ta_object_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_RECEIVER_CALL) {
                if (!ta_ignored_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_ARRAY_CALL) {
                if (!ta_array_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_COLLECTION_CALL || marker->kind == TA_COLLECTION_CONSTRUCTOR) {
                if (!ta_collection_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_CONVERSION_CALL || marker->kind == TA_REGEX_CALL) {
                if (!ta_conversion_argument(reader, &body->writer, &expression)) return 0;
            } else if (marker->kind == TA_NUMBER_CALL) {
                if (!ta_number_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_MATH_CALL) {
                if (!ta_math_argument(reader, body, &expression)) return 0;
            } else if ((marker->kind != TA_FUNCTION_CALL && marker->kind != TA_PRIVATE_CALL && marker->kind != TA_REDUCER_CALL) || expression.depth != marker->base + marker->commas + 1) {
                ta_error(reader, "comma is supported only between arguments");
                return 0;
            }
            ++marker->commas;
            ++reader->position;
            expression.wants_operand = true;
        } else {
            ta_operator operator;
            if (!ta_binary(token, &operator)) break;
            while (expression.count != 0) {
                const ta_operator *top = &expression.operators[expression.count - 1];
                if (top->kind < TA_UNARY) break;
                if ((top->kind == TA_SHORT_CIRCUIT && operator.kind == TA_NULLISH) ||
                    (top->kind == TA_NULLISH && operator.kind == TA_SHORT_CIRCUIT)) {
                    ta_early_error(reader, "parenthesize nullish coalescing with logical operators");
                    return 0;
                }
                if (top->precedence < operator.precedence ||
                    (top->opcode == TA_NUMERIC_POWER && operator.opcode == TA_NUMERIC_POWER)) break;
                if (!ta_reduce(reader, body, &expression)) return 0;
            }
            if (operator.kind == TA_BINARY) operator.code_start = body->writer.output->length;
            if (operator.kind == TA_NULLISH) {
                if (expression.depth == 0) return 0;
                operator.base = --expression.depth;
                operator.value_type = expression.types[operator.base];
                if (!ta_start_nullish(reader, body, &operator)) return 0;
            }
            if (operator.kind == TA_SHORT_CIRCUIT) {
                if (expression.depth == 0) return 0;
                operator.value_type = expression.types[expression.depth - 1];
                if (!ta_start_logical(reader, body, &operator)) return 0;
            }
            expression.operators[expression.count++] = operator;
            expression.wants_operand = true;
            ++reader->position;
        }
    }
    while (expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN)
        if (!ta_finish_optional(reader, body, &expression)) return 0;
    while (!expression.wants_operand && ta_pending_construct(&expression))
        if (!ta_begin_construct(reader, body, &expression, false)) return 0;
    if (expression.wants_operand || !ta_flush(reader, body, &expression) ||
        expression.count != 0 || expression.depth != 1) {
        ta_error(reader, "incomplete expression");
        return 0;
    }
    return expression.types[0];
}
