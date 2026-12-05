/* Lowering of classes: class starts and names, fields, methods and elements, super access, delete. */
#include "compiler-internal.h"

unsigned ta_math_method(ta_token name)
{
    size_t count = sizeof ta_math_methods / sizeof ta_math_methods[0];
    for (unsigned i = 0; i < count; ++i) if (ta_is(name, ta_math_methods[i].name)) return i;
    return (unsigned)count;
}

bool ta_class_runtime_name(ta_reader *r, ta_body *body, uint32_t start)
{
    if (!body->lexical || body->lexical->named_class != start + 1) return true;
    const ta_binding *key = ta_local(body, ta_text("field.key"));
    if (!key) return ta_error(r, "missing computed class name");
    ta_get_binding(body, key);
    ta_call_intrinsic(body, TA_INTRINSIC_FUNCTION_NAME);
    return true;
}

/* A class evaluation's private names (PrivateEnvironment): a new private symbol per name,
 * in a cell its closures capture by the name's own spelling. A method's or an accessor's
 * name carries its placement's brand, entry 0 of that placement's field table. A getter
 * and a setter share one name. The class scope's bindings start at first. */
typedef struct { const ta_token *head; uint32_t first; } ta_class_scope;

static bool ta_class_private_names(ta_reader *r, ta_body *body, ta_class_scope scope)
{
    const ta_token *head = scope.head;
    uint32_t first = scope.first;
    const ta_token *tokens = r->source->tokens;
    uint32_t end = ta_token_at_byte(r, head->class_end);
    for (uint32_t i = ta_token_at_byte(r, head->class_body) + 1; i + 1 < end;) {
        if (ta_is(tokens[i], ";")) { ++i; continue; }
        uint32_t after = ta_token_at_byte(r, tokens[i].class_element_end);
        ta_private_declaration declared;
        bool known = false;
        if (ta_private_element(r, i, &declared)) {
            ta_bytes name = tokens[declared.key].text;
            for (uint32_t b = first; b < body->binding_count && !known; ++b) known = ta_equal(body->bindings[b].name, name);
        } else known = true;
        i = after;
        if (known) continue;
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(r, "private names exceed binding limit");
        uint32_t offset;
        if (!ta_intern_string(r, body, tokens[declared.key], &offset, NULL)) return false;
        ta_integer(&body->writer, offset);
        ta_box_value(body, TA_STRING);
        if (declared.kind == TA_PRIVATE_FIELD) ta_box_value(body, TA_VOID);
        else {
            const ta_binding *table = ta_local(body, declared.is_static ? ta_text("class.statics") : ta_text("class.fields"));
            if (!table) return ta_error(r, "missing class brand");
            ta_get_binding(body, table);
            ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
            ta_number_constant(&body->writer, 0);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_READ);
        }
        ta_integer(&body->writer, declared.kind);
        ta_call_intrinsic(body, TA_INTRINSIC_PRIVATE_NAME);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        ta_binding *binding = &body->bindings[body->binding_count++];
        *binding = (ta_binding){.name = tokens[declared.key].text};
        if (!ta_store_cell_local(r, body, binding)) return false;
    }
    return true;
}

/* Keep the class identity on the WASM operand stack until every key has
 * executed. Its immutable lexical self-name remains in TDZ through that
 * evaluation. Methods close over the cell initialized at the closing brace. */
bool ta_class_start(ta_reader *r, ta_body *body, ta_expression *expr)
{
    ta_token head = ta_peek(r);
    ++r->position;
    uint32_t first = body->binding_count;
    bool named = ta_peek(r).identifier;
    if (named) {
        if (first == TA_MAX_LOCALS) return ta_error(r, "class scope exceeds binding limit");
        ta_binding *inner = &body->bindings[body->binding_count++];
        *inner = (ta_binding){.name = ta_peek(r).text};
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, ta_tag_prefix(0));
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(r, body, inner)) return false;
        ++r->position;
    }
    /* Static initializer closures become unreachable once class evaluation
     * completes. The constructor captures only the instance-field table. */
    bool tables[2] = {false, false};
    for (const ta_class_field *f = head.fields; f; f = f->next) {
        bool is_static = f->kind != TA_FIELD_INSTANCE;
        if (tables[is_static]) continue;
        tables[is_static] = true;
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(r, "class fields exceed binding limit");
        ta_binding *fields = &body->bindings[body->binding_count++];
        *fields = (ta_binding){.name = is_static ? ta_text("class.statics") : ta_text("class.fields")};
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
        if (f->brand) { /* Entry 0: this evaluation's brand, defined with no initializer. */
            ta_box_value(body, TA_VOID);
            ta_box_value(body, TA_VOID);
            ta_integer(&body->writer, TA_PRIVATE_BRAND);
            ta_call_intrinsic(body, TA_INTRINSIC_PRIVATE_NAME);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
            ta_box_value(body, TA_VOID);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        }
        ta_box_value(body, TA_ARRAY);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(r, body, fields)) return false;
    }
    if (!ta_class_private_names(r, body, (ta_class_scope){.head = &head, .first = first})) return false;
    bool derived = ta_take(r, "extends");
    if (!derived && !ta_expect(r, "{")) return false;
    uint32_t id = head.default_constructor;
    if (!id) id = r->source->tokens[head.constructor_token].closure;
    ta_reader constructor = *r;
    if (!id || (!derived && (!ta_emit_closure(&constructor, body, id) || !ta_class_runtime_name(r, body, head.offset)))) return false;
    expr->operators[expr->count++] = (ta_operator){.kind = derived ? TA_CLASS_HERITAGE : TA_CLASS_LITERAL,
        .base = expr->depth, .saved_slot = first, .function = head.constructor_token,
        .code_start = head.class_body, .branch_end = head.offset, .commas = id, .value_type = named};
    return true;
}

/* The private array holds pairs of pre-evaluated keys and initializer
 * closures. Guest calls remain in WASM so effects and exceptions resume at
 * the correct field. Only a class that declares fields emits this sequence. */
bool ta_initialize_fields(ta_reader *r, ta_body *body, const ta_class_field *fields, bool instance)
{
    while (fields && (fields->kind == TA_FIELD_INSTANCE) != instance) fields = fields->next;
    if (!fields) return true;
    const ta_binding *table = ta_local(body, instance ? ta_text("class.fields") : ta_text("class.statics"));
    uint32_t receiver = ta_scratch_slot(body, TA_DYNAMIC);
    if (!table || receiver == UINT32_MAX) return ta_error(r, "class initializer exceeds frame");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
    for (const ta_class_field *f = fields; f; f = f->next) {
        if ((f->kind == TA_FIELD_INSTANCE) != instance) continue;
        if (f->kind != TA_FIELD_BLOCK) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
            ta_get_binding(body, table);
            ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
            ta_number_constant(&body->writer, 2u * f->index);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_READ);
        }
        if (f->initializer) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
            ta_get_binding(body, table);
            ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
            ta_number_constant(&body->writer, 2u * f->index + 1u);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_READ);
            unsigned argc = body->program->closures[f->initializer - 1]->named_class ? 1u : 0u;
            if (argc) {
                ta_get_binding(body, table);
                ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
                ta_number_constant(&body->writer, 2u * f->index);
                ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_READ);
            }
            for (unsigned i = argc; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
            ta_integer(&body->writer, argc);
            ta_call_definition(body, TA_CALL_DISPATCH);
        } else ta_box_value(body, TA_VOID);
        if (f->kind == TA_FIELD_BLOCK) ta_write_byte(&body->writer, TA_OP_DROP);
        else {
            ta_integer(&body->writer, f->name_value);
            ta_call_intrinsic(body, TA_INTRINSIC_FIELD_DEFINE);
        }
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    return !body->writer.failed;
}

/* Parentheses preserve a reference. A following property, call, or update
 * consumes it, so only the last member of the delete operand is removed. */
ta_operator *ta_delete_subject(const ta_reader *reader, ta_expression *expr, uint32_t count, uint32_t after)
{
    while (count) {
        uint8_t kind = expr->operators[count - 1].kind;
        if (kind == TA_OPTIONAL_CHAIN) { --count; continue; }
        if (kind != TA_GROUP || expr->operators[count - 1].commas) break;
        if (after >= reader->source->count || !ta_is(reader->source->tokens[after], ")")) return NULL;
        --count;
        ++after;
    }
    if (!count || expr->operators[count - 1].kind != TA_DELETE_EXPRESSION) return NULL;
    if (after < reader->source->count) {
        ta_token next = reader->source->tokens[after];
        if (ta_is(next, ".") || ta_is(next, "[") || ta_is(next, "(") || ta_is(next, "?.") ||
            ta_update_token(next) || next.kind == TA_TEMPLATE_BEGIN) return NULL;
    }
    return &expr->operators[count - 1];
}

/* Grouping ends a short-circuit chain but preserves a property Reference
 * for a subsequent call. Keep its evaluated receiver until that opening
 * parenthesis, including an optional call after a getter. */
uint32_t ta_delayed_call(const ta_reader *reader, const ta_expression *expr, uint32_t count, uint32_t after)
{
    bool grouped = false;
    while (count) {
        uint8_t kind = expr->operators[count - 1].kind;
        if (kind == TA_OPTIONAL_CHAIN) { --count; continue; }
        if (kind != TA_GROUP || expr->operators[count - 1].commas || after >= reader->source->count ||
            !ta_is(reader->source->tokens[after], ")")) break;
        --count;
        ++after;
        grouped = true;
    }
    if (count && expr->operators[count - 1].kind == TA_NEW_TARGET) return 0;
    bool optional = after < reader->source->count && ta_is(reader->source->tokens[after], "?.");
    if (optional) ++after;
    return (grouped || optional) && after < reader->source->count && ta_is(reader->source->tokens[after], "(") ? after + 1 : 0;
}

/* The actual receiver is checked before a computed key runs. Its method's
 * home prototype is read afterwards: the key may change that prototype. */
bool ta_super_get(ta_reader *r, ta_body *body, ta_expression *expr)
{
    const ta_binding *home = ta_local(body, ta_text("super.home"));
    const ta_binding *self = ta_local(body, ta_text("this"));
    uint32_t temp = ta_scratch_slot(body, TA_DYNAMIC);
    if (!home || !self || temp == UINT32_MAX) return ta_error(r, "super property requires a method home");
    if (ta_delete_subject(r, expr, expr->count, r->position)) {
        ta_write_byte(&body->writer, TA_OP_DROP);
        if (!ta_throw_error(r, body, TA_ERROR_REFERENCEERROR, ta_text("Cannot delete a super property"))) return false;
        ta_integer(&body->writer, 0);
        expr->types[expr->depth++] = TA_BOOLEAN;
        expr->wants_operand = false;
        return true;
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, temp);
    ta_get_binding(body, home);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_PROTOTYPE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, temp);
    ta_get_binding(body, self);
    uint32_t after = r->position, groups = 0;
    while (after < r->source->count && ta_is(r->source->tokens[after], ")") &&
           groups < expr->count && expr->operators[expr->count - 1 - groups].kind == TA_GROUP &&
           !expr->operators[expr->count - 1 - groups].commas) {
        ++after; ++groups;
    }
    uint8_t assignment;
    if (after < r->source->count && ta_assignment_opcode(r->source->tokens[after], &assignment)) {
        if (ta_logical_opcode(assignment)) return ta_error(r, "logical assignment to a super property is not implemented");
        if (assignment && !ta_super_reflect(r, body, false, true)) return false;
        r->position = after + 1;
        expr->count -= groups;
        expr->operators[expr->count++] = (ta_operator){.kind = TA_ARRAY_WRITE, .opcode = assignment,
            .has_object = true, .base = expr->depth};
        expr->wants_operand = true;
        return true;
    }
    if (!ta_super_reflect(r, body, false, false)) return false;
    uint32_t delayed = ta_delayed_call(r, expr, expr->count, r->position);
    if (delayed) {
        if (!ta_argument_locals(r, body, 1)) return false;
        ta_get_binding(body, self);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[0]);
        expr->reference_call = delayed;
        expr->types[expr->depth++] = TA_DYNAMIC;
        expr->wants_operand = false;
        return true;
    }
    if (after < r->source->count && ta_is(r->source->tokens[after], "(")) {
        expr->count -= groups;
        r->position = after + 1;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, temp);
        ta_get_binding(body, self);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, temp);
        expr->operators[expr->count++] = (ta_operator){.kind = TA_METHOD_CALL, .base = expr->depth,
            .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
        expr->wants_operand = true;
    } else {
        expr->types[expr->depth++] = TA_DYNAMIC;
        expr->wants_operand = false;
    }
    return true;
}

const ta_lexical *ta_nonarrow_scope(const ta_body *body)
{
    const ta_lexical *scope = body->lexical;
    while (scope && scope->arrow)
        scope = scope->owner < body->program->definitions ? NULL : body->program->closures[scope->owner - body->program->definitions];
    return scope;
}

/* The object and key stay on the WASM stack while the value is evaluated.
 * Reusing an expression marker for each member bounds workspace by nesting. */
bool ta_class_method(ta_reader *r, ta_body *body, ta_operator *marker)
{
    if (marker->field) {
        ta_class_field *field = marker->field;
        if (field->initializer) {
            const ta_function *fn = &body->program->closures[field->initializer - 1]->source;
            ta_reader value = *r;
            value.position = fn->body;
            uint32_t end = fn->end;
            while (value.position < end && ta_is(ta_peek(&value), "(") && ta_is(r->source->tokens[end - 1], ")")) {
                ++value.position;
                --end;
            }
            ta_token first = ta_peek(&value);
            if (first.closure) {
                const ta_lexical *nested = body->program->closures[first.closure - 1];
                field->name_value = nested->after == end && !nested->source.name.length;
            }
            if (!ta_emit_closure(r, body, field->initializer)) return false;
        } else ta_integer(&body->writer, 0);
        const ta_binding *table = ta_local(body, field->kind == TA_FIELD_INSTANCE ? ta_text("class.fields") : ta_text("class.statics"));
        if (!table) return ta_error(r, "missing class field environment");
        ta_get_binding(body, table);
        ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        ta_integer(&body->writer, field->kind != TA_FIELD_INSTANCE);
        ta_call_intrinsic(body, TA_INTRINSIC_FIELD_REGISTER);
        r->position = field->after;
        marker->opcode = TA_LITERAL_NAME;
        return true;
    }
    ta_token head = ta_peek(r);
    if (head.form != TA_FORM_METHOD || !head.closure)
        return ta_error(r, "expected a supported class method");
    if (!ta_check_accessor(r, body, marker->accessor) || !ta_emit_closure(r, body, head.closure)) return false;
    ta_integer(&body->writer, (marker->has_object ? TA_METHOD_STATIC : 0u) | marker->accessor);
    ta_call_intrinsic(body, TA_INTRINSIC_CLASS_METHOD);
    marker->opcode = TA_LITERAL_NAME;
    return true;
}

bool ta_class_element(ta_reader *r, ta_body *body, ta_expression *expr)
{
    ta_operator *marker = &expr->operators[expr->count - 1];
    if (ta_take(r, ";")) return true;
    if (ta_take(r, "}")) {
        if (marker->value_type) {
            uint32_t temp = ta_scratch_slot(body, TA_BOOLEAN);
            if (temp == UINT32_MAX) return ta_error(r, "class initialization exceeds local limit");
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, temp);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->bindings[marker->saved_slot].slot);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, temp);
            ta_box_value(body, TA_FUNCTION);
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, temp);
        }
        const ta_class_field *fields = body->program->closures[marker->commas - 1]->fields;
        if (fields) {
            ta_box_value(body, TA_FUNCTION);
            if (!ta_initialize_fields(r, body, fields, false)) return false;
            ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        }
        body->binding_count = marker->saved_slot;
        expr->types[expr->depth++] = TA_FUNCTION;
        expr->wants_operand = false;
        --expr->count;
        return true;
    }
    if (marker->function && r->position + 1 == marker->function) {
        ta_token ctor = r->source->tokens[marker->function];
        r->position = body->program->closures[ctor.closure - 1]->after;
        return true;
    }
    marker->field = ta_peek(r).fields;
    if (marker->field && marker->field->kind == TA_FIELD_BLOCK) {
        ta_box_value(body, TA_VOID);
        return ta_class_method(r, body, marker);
    }
    marker->has_object = marker->field ? marker->field->kind == TA_FIELD_STATIC : ta_is(ta_peek(r), "static") && r->position + 1 < r->source->count &&
                         r->source->tokens[r->position + 1].form != TA_FORM_METHOD;
    if (marker->field) {
        uint32_t key = ta_token_at_byte(r, ta_peek(r).field_property);
        while (r->position < key) {
            if (!ta_take(r, "static") && !ta_take(r, "public") && !ta_take(r, "private") &&
                !ta_take(r, "protected") && !ta_take(r, "readonly") && !ta_take(r, "override"))
                return ta_error(r, "unsupported class field modifier");
        }
    } else if (marker->has_object) ++r->position;
    if (marker->field && ta_class_named_key(ta_peek(r), marker->has_object ? "prototype" : "constructor"))
        return ta_early_error(r, "reserved class field name");
    bool generator = ta_is(ta_peek(r), "*");
    if (generator && !ta_line_break(r)) { /* A field before it needs its semicolon: `async *m() {}` is no method. */
        ta_token previous = r->source->tokens[r->position - 1];
        if (!ta_is(previous, ";") && !ta_is(previous, "}") && !ta_is(previous, "{") && !ta_is(previous, "static"))
            return ta_early_error(r, "class field needs a semicolon before a generator method");
    }
    marker->accessor = ta_accessor_prefix(r);
    if ((marker->accessor || generator) && ta_class_named_key(ta_peek(r), marker->has_object ? "prototype" : "constructor"))
        return ta_early_error(r, "reserved class accessor name");
    if (ta_take(r, "[")) { marker->opcode = TA_COMPUTED_NAME; return true; }
    ta_token key = ta_peek(r);
    if (ta_private_identifier(key)) {
        const ta_binding *name = ta_local(body, key.text);
        if (!name) return ta_error(r, "missing private name");
        ta_get_binding(body, name);
    } else if (key.kind == TA_WORD || key.kind == TA_LITERAL_STRING) {
        uint32_t offset;
        if (!ta_intern_string(r, body, key, &offset, NULL)) return false;
        ta_integer(&body->writer, offset);
        ta_box_value(body, TA_STRING);
    } else if (ta_bigint_token(key)) {
        if (!ta_emit_bigint(r, body, key.text)) return false;
        ta_box_value(body, TA_BIGINT);
    } else if (key.kind == TA_LITERAL_NUMBER) {
        double n;
        if (!ta_parse_number(key.text, TA_NUMBER_SOURCE, &n)) return ta_error(r, "invalid class method key");
        ta_number_constant(&body->writer, n);
        ta_box_value(body, TA_NUMBER);
    } else return ta_error(r, "unsupported class method key");
    ++r->position;
    return ta_class_method(r, body, marker);
}
