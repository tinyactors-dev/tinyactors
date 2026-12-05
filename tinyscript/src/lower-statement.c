/* Lowering of simple statements: output, assignment, completions and returns, labels and loop
 * exits. */
#include "compiler-internal.h"

static bool ta_write_string(ta_reader *reader, ta_body *body)
{
    ta_token token = ta_peek(reader);
    if (token.kind != TA_LITERAL_STRING || token.text.length < 2)
        return ta_error(reader, "expected string literal");
    ++reader->position;
    body->program->export_memory = true;
    ta_arena *scratch = body->program->scratch;
    size_t used = scratch->used;
    if (token.text.length > SIZE_MAX / 2) return ta_error(reader, "string literal exceeds workspace");
    size_t capacity = (token.text.length - 2) * 2;
    ta_buffer units = {ta_allocate(scratch, capacity, 1), capacity, 0};
    if (units.data == NULL) return ta_error(reader, "string literal exceeds workspace");
    size_t start = body->program->data.length;
    bool valid = ta_string_decode(token.text, &units);
    bool stored = valid && ta_string_utf8((ta_bytes){units.data, units.length}, &body->program->data);
    scratch->used = used;
    if (!valid) return ta_early_error(reader, "invalid string literal");
    if (!stored) return ta_error(reader, "literal data workspace exhausted");
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)start);
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)(body->program->data.length - start));
    return true;
}

/* console.log(x), one argument and no spread: the direct form, whose effect carries x as it is.
 * Any other console call (no argument, several, a spread, warn or error) is an ordinary call of the
 * namespace's member, whose native formats its arguments into one message (builtin-global.c). */
static bool ta_direct_log(const ta_reader *reader)
{
    const ta_tokens *source = reader->source;
    uint32_t at = reader->position;
    if (at + 4 >= source->count || !ta_is(source->tokens[at], "console") || !ta_is(source->tokens[at + 1], ".") ||
        !ta_is(source->tokens[at + 2], "log") || !ta_is(source->tokens[at + 3], "(") ||
        ta_is(source->tokens[at + 4], ")") || ta_is(source->tokens[at + 4], "...")) return false;
    uint32_t depth = 0;
    for (uint32_t i = at + 4; i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (depth == 0) return true;
            --depth;
        } else if (depth == 0 && ta_is(token, ",")) return false;
    }
    return false;
}

static bool ta_log(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, "console") || !ta_expect(reader, ".") || !ta_expect(reader, "log") || !ta_expect(reader, "(")) return false;
    uint32_t capability = TA_INTRINSIC_LOG_NUMBER;
    if (ta_peek(reader).kind == TA_LITERAL_STRING && reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], ")")) {
        if (!ta_write_string(reader, body)) return false;
        capability = TA_INTRINSIC_LOG_TEXT;
    } else if (body->function->arguments_main &&
               ta_equal(ta_peek(reader).text, body->function->parameters[0])) {
        ++reader->position;
        if (!ta_expect(reader, ".") || !ta_expect(reader, "join") || !ta_expect(reader, "(") ||
            !ta_write_string(reader, body) || !ta_expect(reader, ")")) return false;
        capability = TA_INTRINSIC_LOG_ARGUMENTS;
    } else {
        uint8_t type = ta_compile_expression(reader, body);
        if (type == TA_DYNAMIC) capability = TA_INTRINSIC_LOG_VALUE;
        else if (type == TA_BIGINT) capability = TA_INTRINSIC_BIGINT_LOG;
        else if (type == TA_STRING) capability = TA_INTRINSIC_STRING_LOG;
        else if (type == 0) return false;
        else if (type != TA_NUMBER) {
            ta_box_value(body, type); /* An object, a boolean, undefined: logged as its text. */
            capability = TA_INTRINSIC_LOG_VALUE;
        }
    }
    if (!ta_expect(reader, ")")) return false;
    ta_call_intrinsic(body, capability);
    return ta_end_statement(reader);
}

/* value: the assignment is an expression's operand, and leaves the value it assigned. */
typedef struct { ta_binding *binding; uint8_t opcode; bool value; } ta_assignment_operation;

bool ta_assignment_opcode(ta_token token, uint8_t *opcode)
{
    if (!token.text.length || token.text.data[token.text.length - 1] != '=') return false;
    static const struct { const char *text; uint8_t opcode; } operators[] = {
        {"=", 0},
        {"+=", TA_OP_F64_ADD},
        {"-=", TA_OP_F64_SUB},
        {"*=", TA_OP_F64_MUL},
        {"**=", TA_NUMERIC_POWER},
        {"%=", TA_NUMERIC_REMAINDER},
        {"&=", TA_OP_I32_AND},
        {"|=", TA_OP_I32_OR},
        {"^=", TA_OP_I32_XOR},
        {"<<=", TA_OP_I32_SHL},
        {">>=", TA_OP_I32_SHR_S},
        {">>>=", TA_OP_I32_SHR_U},
        {"/=", TA_OP_F64_DIV},
        {"?" "?=", TA_ASSIGN_NULLISH},
        {"||=", TA_ASSIGN_OR},
        {"&&=", TA_ASSIGN_AND},
    };
    for (unsigned i = 0; i < sizeof operators / sizeof operators[0]; ++i) {
        if (!ta_is(token, operators[i].text)) continue;
        *opcode = operators[i].opcode;
        return true;
    }
    return false;
}

/* The assigned value, of the type the binding holds, is on the stack: set it,
 * and for an expression leave it there too (13.15.2 step 1.f). */
static bool ta_assigned(ta_reader *reader, ta_body *body, ta_assignment_operation operation)
{
    uint32_t saved = 0;
    uint8_t type = operation.binding->cell ? TA_DYNAMIC : operation.binding->type;
    if (operation.value) {
        saved = ta_scratch_slot(body, type);
        if (saved == UINT32_MAX) return ta_error(reader, "assignment exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    }
    ta_set_binding(body, operation.binding);
    if (!operation.value) return ta_end_statement(reader);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    return true;
}

/* name = value where name resolves to no binding: a property of the global
 * object, which must exist in strict code. It is resolved before the RHS,
 * which may add the property or throw; PutValue uses that reference. */
static bool ta_unresolved_global(ta_reader *reader, const ta_body *body)
{
    ta_token head = ta_peek(reader);
    return ta_callable(body->program, reader->source_index, head.text) == UINT32_MAX &&
        (ta_global_type(head) < 0 || ta_is(head, "globalThis") || ta_is(head, "NaN") ||
         ta_is(head, "undefined") || ta_is(head, "Infinity"));
}

static bool ta_global_assignment(ta_reader *reader, ta_body *body, bool value)
{
    ta_token head = ta_peek(reader);
    uint32_t offset, slot = ta_scratch_slot(body, TA_DYNAMIC);
    if (slot == UINT32_MAX) return ta_error(reader, "global assignment exceeds local workspace");
    if (!ta_intern_string(reader, body, head, &offset, NULL)) return false;
    ta_global_has(body, offset);
    reader->position += 2;
    uint8_t rhs = ta_compile_expression(reader, body);
    if (!rhs) return false;
    ta_box_value(body, rhs);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    if (!ta_require_reference(reader, body, head)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_integer(&body->writer, offset);
    ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_PUT);
    if (value) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    return true;
}

static bool ta_assignment(ta_reader *reader, ta_body *body, ta_assignment_operation operation)
{
    ta_binding *binding = operation.binding;
    uint8_t opcode = operation.opcode;
    bool readonly = !binding->writable;
    reader->position += 2;
    uint32_t rhs = reader->position;
    size_t start = body->writer.output->length;
    bool late_read = !readonly && !binding->cell && !binding->module && binding->type == TA_NUMBER &&
        (opcode == TA_OP_F64_ADD || opcode == TA_OP_F64_MUL);
    if (binding->cell && !readonly) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, binding->slot);
    if (opcode != 0 && !late_read) {
        ta_get_binding(body, binding);
        if (readonly) ta_box_value(body, binding->type);
    }
    size_t right_start = body->writer.output->length;
    uint8_t type = ta_compile_expression(reader, body);
    if (type == 0) return false;
    if (late_read) {
        /* Leave the operand stack empty while evaluating a call or branch.
         * An unaliased numeric local cannot change unless the RHS names it.
         * In that case preserve the original source evaluation order. */
        size_t end = body->writer.output->length;
        ta_get_binding(body, binding);
        for (uint32_t i = rhs; i < reader->position; ++i) {
            if (!ta_equal(reader->source->tokens[i].text, binding->name)) continue;
            if (!ta_insert_conversion(body, start, end)) return ta_error(reader, "assignment exceeds workspace");
            break;
        }
    }
    if (binding->cell || binding->type == TA_DYNAMIC || readonly) {
        ta_box_value(body, type);
        if (opcode) ta_compound_value(body, opcode);
        if (readonly) {
            /* A simple assignment evaluates its RHS before SetMutableBinding
             * observes a local TDZ. A compound assignment has already read it.
             * Import aliases always reject SetMutableBinding directly. */
            if (!opcode && !binding->imported) {
                if (binding->cell) {
                    ta_get_binding(body, binding);
                    ta_write_byte(&body->writer, TA_OP_DROP);
                } else ta_check_initialized(body, binding->flag);
            }
            if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Assignment to a read-only binding"))) return false;
            if (!operation.value) return ta_end_statement(reader);
            ta_box_value(body, TA_VOID); /* Not reached: the operand the expression expects. */
            return true;
        }
        return ta_assigned(reader, body, operation);
    }
    if (ta_bitwise_operator(opcode)) {
        if (ta_emit_bits(body, opcode, binding->type, type, right_start) != binding->type)
            return ta_widen_binding(reader, body, binding, "bitwise assignment type mismatch");
        return ta_assigned(reader, body, operation);
    }
    if (type != binding->type || (opcode != 0 && type != TA_NUMBER && type != TA_BIGINT &&
        !(type == TA_STRING && opcode == TA_OP_F64_ADD)))
        return ta_widen_binding(reader, body, binding, "assignment type mismatch");
    if (opcode != 0 && type == TA_BIGINT) {
        if (ta_bigint_operation_code(body, opcode) == 0)
            return ta_error(reader, "BigInt compound assignment operator is not implemented");
    } else if (type == TA_STRING && opcode == TA_OP_F64_ADD) {
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
    } else if (opcode == TA_NUMERIC_REMAINDER) {
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_REMAINDER);
    } else if (opcode == TA_NUMERIC_POWER) {
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_POWER);
    } else if (opcode != 0) {
        ta_write_byte(&body->writer, opcode);
    }
    return ta_assigned(reader, body, operation);
}

/* A generator's body completes with the value on the stack (27.5.3.2): generator_return gives the
 * caller of next { value, done: true }, or gives the embedder's body the value to return. */
void ta_generator_completion(ta_body *body)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->generator);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->generator - 1);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->generator);
    ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_RETURN);
}

/* Typed return locals keep references alive while finally runs and preserve
 * the caller ABI without boxing numeric returns. Nested finalizers forward
 * the pending result through the same path as a source return. */
bool ta_ordinary_return(ta_reader *reader, ta_body *body, uint8_t type)
{
    ta_cleanup *cleanup = body->cleanup;
    if (!cleanup) {
        if (body->lexical && body->lexical->source.callable_kind == TA_JS_DERIVED) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, ta_local(body, ta_text("this"))->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_DERIVED_RESULT);
        }
        if (body->generator) ta_generator_completion(body);
        ta_write_byte(&body->writer, TA_OP_RETURN);
        return true;
    }
    cleanup->returns = true;
    if (type != TA_VOID) {
        if (!cleanup->return_slot) {
            ta_function *fn = body->function;
            uint32_t slot = fn->parameter_count + fn->local_count;
            if (slot >= TA_MAX_LOCALS) return ta_error(reader, "finally return exceeds local limit");
            fn->local_types[fn->local_count++] = type;
            cleanup->return_slot = slot + 1;
        }
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->return_slot - 1);
    }
    ta_integer(&body->writer, TA_TINYSCRIPT_RETURN);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->kind);
    ta_index_instruction(&body->writer, TA_OP_BR, body->labels - cleanup->label);
    return true;
}

/* An assignment to a name as the operand of an expression (13.15.2): a = b = 3,
 * f(c = 4), U || (U = {}), d ??= x. The reader is at the name, before its
 * assignment operator. Returns the type of the value it leaves, or 0. */
uint8_t ta_assignment_value(ta_reader *reader, ta_body *body)
{
    ta_token head = ta_peek(reader);
    uint8_t opcode = 0;
    if (reader->position + 1 >= reader->source->count ||
        !ta_assignment_opcode(reader->source->tokens[reader->position + 1], &opcode)) return 0;
    if (ta_is(head, "eval") || ta_is(head, "arguments")) {
        ta_early_error(reader, "eval and arguments cannot be assigned in strict code");
        return 0;
    }
    ta_binding location;
    ta_binding *binding = ta_resolve_value(reader, body, head.text, &location);
    if (!binding && !opcode && ta_unresolved_global(reader, body))
        return ta_global_assignment(reader, body, true) ? TA_DYNAMIC : 0;
    if (!binding) {
        if (!opcode) { ta_error(reader, "unsupported assignment target"); return 0; }
        if (!ta_global_update_target(reader, body, head, &location)) return 0;
        binding = &location;
    }
    uint8_t type = binding->cell || binding->type == TA_DYNAMIC || !binding->writable ? TA_DYNAMIC : binding->type;
    if (!ta_logical_opcode(opcode))
        return ta_assignment(reader, body, (ta_assignment_operation){binding, opcode, true}) ? type : 0;
    /* The value is the binding's when the test keeps it, else the one assigned. */
    uint32_t old = ta_temporary_local(body, TA_DYNAMIC);
    if (old == UINT32_MAX) { ta_error(reader, "logical assignment exceeds local limit"); return 0; }
    ta_get_binding(body, binding);
    ta_box_value(body, binding->type);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, old);
    if (!ta_logical_test(reader, body, opcode)) return 0;
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    if (!ta_assignment(reader, body, (ta_assignment_operation){binding, 0, true})) return 0;
    ta_box_value(body, type);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, old);
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
    return TA_DYNAMIC;
}

/* Returns the value of the type on the stack: the result type it infers, or widens. */
bool ta_return_value(ta_reader *reader, ta_body *body, uint8_t type)
{
    if (body->function->infer_result && !body->saw_return) body->function->result_type = type;
    body->saw_return = true;
    if (body->function->result_type == TA_DYNAMIC) { ta_box_value(body, type); type = TA_DYNAMIC; }
    if (type != body->function->result_type) {
        /* A TypeScript annotation cannot constrain a replacement method
         * or a property read. Preserve the observed JavaScript result. */
        if (!body->function->infer_result &&
            (type != TA_DYNAMIC || body->function->result_type == TA_VOID))
            return ta_error(reader, "return type mismatch");
        body->widen_result = true;
        return false;
    }
    return ta_ordinary_return(reader, body, type);
}

bool ta_simple_statement(ta_reader *reader, ta_body *body)
{
    if (ta_peek(reader).kind == TA_OVERLOAD) { ++reader->position; return true; }
    if (ta_peek(reader).type_fact == TA_TS_DECLARATION) {
        reader->position = ta_token_at_byte(reader, ta_peek(reader).type_end);
        return true;
    }
    if (ta_take(reader, ";")) return true;
    if (ta_take(reader, "debugger")) return ta_end_statement(reader);
    /* Strict code has no with statement (14.11.1): all code Tinyscript compiles is strict. */
    if (ta_is(ta_peek(reader), "with")) return ta_early_error(reader, "a with statement is not allowed in strict code");
    ta_token head = ta_peek(reader);
    if (head.class_declaration) {
        ta_binding *outer = ta_local(body, reader->source->tokens[reader->position + 1].text);
        if (!outer) return ta_error(reader, "missing class declaration binding");
        if (!outer->global) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, outer->slot);
        ta_tokens limited = *reader->source;
        limited.count = ta_token_at_byte(reader, head.class_end);
        ta_reader at = *reader; at.source = &limited;
        if (ta_compile_expression(&at, body) != TA_FUNCTION || at.position != limited.count) return false;
        ta_box_value(body, TA_FUNCTION);
        if (outer->global) ta_integer(&body->writer, outer->slot);
        ta_call_intrinsic(body, outer->global ? TA_INTRINSIC_INITIALIZE_LEXICAL : TA_INTRINSIC_CELL_INIT);
        reader->position = at.position;
        return true;
    }
    if (head.form == TA_FORM_DECLARATION && head.closure) {
        reader->position = body->program->closures[head.closure - 1]->after;
        return true;
    }
    if (ta_take(reader, "var")) return ta_var_statement(reader, body);
    if (ta_take(reader, "const")) return ta_declare(reader, body, false);
    if (ta_take(reader, "let")) return ta_declare(reader, body, true);
    if (!ta_module_name(body->program, reader->source_index, ta_peek(reader).text) && ta_direct_log(reader)) return ta_log(reader, body);
    if (ta_take(reader, "throw")) {
        uint32_t keyword = reader->position - 1;
        if (ta_line_break(reader)) return ta_early_error(reader, "line break after throw");
        uint8_t type = ta_compile_sequence(reader, body);
        if (!type) return false;
        ta_box_value(body, type);
        body->program->exception_tag = true;
        ta_mark_token(body, keyword);
        ta_index_instruction(&body->writer, TA_OP_THROW, 0);
        return ta_end_statement(reader);
    }
    if (ta_take(reader, "return")) {
        if (body->function->script || (body->lexical && body->lexical->static_block) ||
            ta_module_start(body)) return ta_early_error(reader, "return outside a function");
        bool empty = ta_line_break(reader) || ta_is(ta_peek(reader), ";") || ta_is(ta_peek(reader), "}");
        uint8_t type = empty ? TA_VOID : ta_compile_sequence(reader, body);
        if (type == 0 || !ta_return_value(reader, body, type)) return false;
        return ta_end_statement(reader);
    }
    ta_binding location;
    ta_binding *binding = ta_resolve_value(reader, body, ta_peek(reader).text, &location);
    if (!binding && head.identifier && reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "=") &&
        !ta_is(head, "eval") && /* Planned, so no global type: still an early error below. */
        ta_unresolved_global(reader, body)) {
        return ta_global_assignment(reader, body, false) && ta_end_statement(reader);
    }
    if (head.identifier && reader->position + 1 < reader->source->count) {
        uint8_t opcode;
        if (ta_assignment_opcode(reader->source->tokens[reader->position + 1], &opcode)) {
            if (ta_is(head, "eval") || ta_is(head, "arguments"))
                return ta_early_error(reader, "eval and arguments cannot be assigned in strict code");
            if (!binding) {
                if (!opcode) return ta_error(reader, "unsupported assignment target");
                if (!ta_global_update_target(reader, body, head, &location)) return false;
                binding = &location;
            }
            if (ta_logical_opcode(opcode)) {
                /* The branch holds the plain assignment, so a read-only
                 * binding throws only when the assignment takes place. */
                ta_get_binding(body, binding);
                ta_box_value(body, binding->type);
                if (!ta_logical_test(reader, body, opcode)) return false;
                ta_empty_block(&body->writer, TA_OP_IF);
                ++body->labels;
                if (!ta_assignment(reader, body, (ta_assignment_operation){binding, 0, false})) return false;
                ta_write_byte(&body->writer, TA_OP_END);
                --body->labels;
                return true;
            }
            return ta_assignment(reader, body, (ta_assignment_operation){binding, opcode, false});
        }
    }
    if (reader->position + 1 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 1];
        bool prefix = ta_update_token(head);
        ta_reader after = *reader;
        after.position += 2;
        if ((prefix || (binding && ta_update_token(next) && ta_same_line_after(reader))) &&
            (ta_is(ta_peek(&after), ";") || ta_is(ta_peek(&after), "}") || !ta_peek(&after).text.length)) {
            const ta_binding *target = prefix ? ta_resolve_value(reader, body, next.text, &location) : binding;
            if (!target) {
                if (!ta_global_update_target(reader, body, prefix ? next : head, &location)) return false;
                target = &location;
            }
            uint8_t opcode = ta_is(prefix ? head : next, "++") ? TA_OP_F64_ADD : TA_OP_F64_SUB;
            return ta_update_local(reader, body, target, opcode, TA_DISCARD_UPDATE) && ta_end_statement(reader);
        }
    }
    uint8_t type = ta_compile_sequence(reader, body);
    if (type == 0) return false;
    if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return ta_end_statement(reader);
}

uint8_t ta_compile_sequence(ta_reader *reader, ta_body *body)
{
    uint8_t type = ta_compile_expression(reader, body);
    while (type != 0 && ta_take(reader, ",")) {
        if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
        type = ta_compile_expression(reader, body);
    }
    return type;
}

void ta_empty_block(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, TA_VOID);
}

void ta_open_label(ta_body *body, uint8_t opcode)
{
    ta_empty_block(&body->writer, opcode);
    ++body->labels;
}

void ta_close_label(ta_body *body)
{
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
}

/* The target of a break or continue without a label: the innermost loop or switch (a switch
 * passes continue on to its loop), never a labelled block. */
ta_loop *ta_unlabelled_target(ta_body *body, bool stop)
{
    ta_loop *loop = body->loop;
    while (loop && (loop->label_only || (!stop && !loop->iterates && !loop->next))) loop = loop->parent;
    return loop;
}

bool ta_exit_loop(ta_reader *reader, ta_body *body, ta_loop_exit exit)
{
    if (exit.stop) {
        for (ta_loop *loop = body->loop; loop; loop = loop->parent)
            if (loop == exit.target) { loop->breaks = true; break; }
    }
    uint32_t label = exit.stop ? exit.target->stop : exit.target->next;
    ta_cleanup *cleanup = body->cleanup;
    if (cleanup != NULL && cleanup->label > label) {
        /* A finally or an iterator's close runs first; its end goes on to the target. */
        uint32_t index = 0;
        while (index < cleanup->exit_count &&
               (cleanup->exits[index].target != exit.target || cleanup->exits[index].stop != exit.stop)) ++index;
        if (index == TA_CLEANUP_EXITS) return ta_error(reader, "more than four loop exits through one finally or iterator loop");
        if (index == cleanup->exit_count) cleanup->exits[cleanup->exit_count++] = exit;
        ta_integer(&body->writer, TA_BREAK_LOOP + index);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->kind);
        label = cleanup->label;
    }
    ta_index_instruction(&body->writer, TA_OP_BR, body->labels - label);
    return true;
}

bool ta_forward_loop_exits(ta_reader *reader, ta_body *body, const ta_cleanup *cleanup)
{
    for (uint32_t index = 0; index < cleanup->exit_count; ++index) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
        ta_integer(&body->writer, TA_BREAK_LOOP + index);
        ta_write_byte(&body->writer, TA_OP_I32_EQ);
        ta_open_label(body, TA_OP_IF);
        if (!ta_exit_loop(reader, body, cleanup->exits[index])) return false;
        ta_close_label(body);
    }
    return true;
}

bool ta_condition(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, "(")) return false;
    uint8_t type = ta_compile_sequence(reader, body);
    if (!ta_truth(reader, body, type)) return false;
    return ta_expect(reader, ")");
}
