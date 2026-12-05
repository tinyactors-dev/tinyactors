/* Lowering of binding patterns (ECMA-262 8.6.2, 14.3.3): object patterns
 * read properties, array patterns drive the iterator protocol in guest
 * code. The walk keeps its nesting on an explicit stack. */
#include "compiler-internal.h"

enum { TA_PATTERN_DEPTH = 32 };

typedef struct {
    uint32_t source; /* Local holding the value the pattern destructures. */
    uint32_t iterator, next, done, step; /* An array pattern's iterator record; done is i32. */
    uint32_t first_key, key_count; /* An object pattern's keys, kept for its rest. */
    uint32_t resume; /* Token after the pattern's default; zero when it has none. */
    bool array, rest, started, ended; /* ended: a rest element was the last one. */
} ta_pattern_frame;

/* The reference an assignment pattern's element writes: a name, or a
 * member whose base and key were evaluated before the value was read. */
typedef struct {
    uint32_t name; /* The name's token, inside any parentheses. */
    uint32_t object, key;
    bool member;
} ta_pattern_target;

typedef struct {
    ta_pattern_frame frames[TA_PATTERN_DEPTH];
    uint32_t keys[TA_MAX_LOCALS];
    uint32_t depth, key_count;
    ta_pattern_target target;
} ta_pattern_walk;

/* The index of the bracket that closes the one at open. */
uint32_t ta_pattern_close(const ta_tokens *source, uint32_t open)
{
    uint32_t depth = 0;
    for (uint32_t i = open; i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if ((ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) && --depth == 0) return i;
    }
    return source->count;
}

bool ta_pattern_head(ta_token token)
{
    return ta_is(token, "[") || ta_is(token, "{");
}

void ta_dynamic_constant(ta_writer *writer, uint8_t kind)
{
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(kind));
}

static void ta_is_undefined(ta_body *body, uint32_t slot)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_dynamic_constant(&body->writer, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
}

static bool ta_pattern_local(ta_reader *reader, ta_body *body, uint32_t *slot)
{
    *slot = ta_temporary_local(body, TA_DYNAMIC);
    return *slot != UINT32_MAX || ta_error(reader, "pattern exceeds local limit");
}

/* Whether the pattern opening at open has a rest element of its own. */
static bool ta_has_rest(const ta_tokens *source, uint32_t open)
{
    uint32_t close = ta_pattern_close(source, open);
    for (uint32_t i = open + 1; i < close; ++i) {
        if (ta_is(source->tokens[i], "...")) return true;
        if (ta_is(source->tokens[i], "(") || ta_pattern_head(source->tokens[i])) i = ta_pattern_close(source, i);
    }
    return false;
}

/* One iterator step into value: undefined once the iterator is done. */
static void ta_iterator_step(ta_body *body, const ta_pattern_frame *frame, uint32_t value)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_GET, frame->done);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_I64);
    ta_box_value(body, TA_VOID);
    ta_write_byte(w, TA_OP_ELSE);
    ta_dispatch_no_arguments(body, frame->iterator, frame->next);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->step);
    ta_read_protocol_property(body, frame->step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_DONE);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, frame->done);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_I64);
    ta_box_value(body, TA_VOID);
    ta_write_byte(w, TA_OP_ELSE);
    ta_read_protocol_property(body, frame->step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_VALUE);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
}

/* Append the iterator's remaining values to the array in the local list. */
static void ta_iterator_drain(ta_body *body, const ta_pattern_frame *frame, uint32_t list)
{
    ta_writer *w = &body->writer;
    ta_empty_block(w, TA_OP_BLOCK);
    ta_empty_block(w, TA_OP_LOOP);
    ta_index_instruction(w, TA_OP_LOCAL_GET, frame->done);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_dispatch_no_arguments(body, frame->iterator, frame->next);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->step);
    ta_read_protocol_property(body, frame->step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_DONE);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, frame->done);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, list);
    ta_read_protocol_property(body, frame->step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_VALUE);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
    ta_write_byte(w, TA_OP_DROP);
    ta_index_instruction(w, TA_OP_BR, 0);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
}

/* The rest of the iterator's values, in a new array. */
static bool ta_iterator_rest(ta_reader *reader, ta_body *body, const ta_pattern_frame *frame, uint32_t value)
{
    ta_writer *w = &body->writer;
    uint32_t list = ta_temporary_local(body, TA_ARRAY);
    if (list == UINT32_MAX) return ta_error(reader, "pattern exceeds local limit");
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    ta_index_instruction(w, TA_OP_LOCAL_SET, list);
    ta_iterator_drain(body, frame, list);
    ta_index_instruction(w, TA_OP_LOCAL_GET, list);
    ta_box_value(body, TA_ARRAY);
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    return true;
}

/* GetIterator(source, sync) and the record's next method. */
static bool ta_open_array(ta_reader *reader, ta_body *body, ta_pattern_frame *frame)
{
    if (!ta_pattern_local(reader, body, &frame->iterator) || !ta_pattern_local(reader, body, &frame->next) ||
        !ta_pattern_local(reader, body, &frame->step)) return false;
    frame->done = ta_temporary_local(body, TA_BOOLEAN);
    if (frame->done == UINT32_MAX) return ta_error(reader, "pattern exceeds local limit");
    ta_writer *w = &body->writer;
    ta_read_protocol_property(body, frame->source, ta_tag_prefix(TA_SYMBOL) | (uint32_t)TA_WELL_KNOWN_ITERATOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->next);
    ta_dispatch_no_arguments(body, frame->source, frame->next);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->iterator);
    ta_read_protocol_property(body, frame->iterator, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->next);
    ta_integer(w, 0); /* A pattern in a loop opens a new iterator each time. */
    ta_index_instruction(w, TA_OP_LOCAL_SET, frame->done);
    return true;
}

/* A spread element (ECMA-262 13.2.4.1): the array and the value on the stack;
 * the value's iterator appends each of its values, and the array stays. */
bool ta_spread_elements(ta_reader *reader, ta_body *body)
{
    ta_pattern_frame frame = {0};
    uint32_t list = ta_temporary_local(body, TA_ARRAY);
    if (list == UINT32_MAX || !ta_pattern_local(reader, body, &frame.source)) return ta_error(reader, "spread exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, frame.source);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, list);
    if (!ta_open_array(reader, body, &frame)) return false;
    ta_iterator_drain(body, &frame, list);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, list);
    return true;
}

/* IteratorClose for a normal or break completion (ECMA-262 7.4.11): the
 * iterator's return method, when it has one, called with no arguments and
 * its result required to be an object. The method's local is overwritten. */
bool ta_close_iterator(ta_reader *reader, ta_body *body, ta_iterator_slots slots)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_GET, slots.iterator);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = ta_text("return")})) return false;
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, slots.method);
    ta_dynamic_constant(w, TA_VOID);
    ta_write_byte(w, TA_OP_I64_NE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, slots.method);
    ta_dynamic_constant(w, TA_NULL);
    ta_write_byte(w, TA_OP_I64_NE);
    ta_write_byte(w, TA_OP_I32_AND);
    ta_empty_block(w, TA_OP_IF);
    ta_dispatch_no_arguments(body, slots.iterator, slots.method);
    if (slots.awaits) ta_await_value(body); /* AsyncIteratorClose (7.4.13) */
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    return true;
}

/* IteratorClose when the pattern ends before the iterator does. */
static bool ta_close_array(ta_reader *reader, ta_body *body, const ta_pattern_frame *frame)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, frame->done);
    ta_write_byte(&body->writer, TA_OP_I32_EQZ);
    ta_empty_block(&body->writer, TA_OP_IF);
    if (!ta_close_iterator(reader, body, (ta_iterator_slots){frame->iterator, frame->next, false})) return false;
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

/* RequireObjectCoercible(source). */
static bool ta_open_object(ta_reader *reader, ta_body *body, const ta_pattern_frame *frame)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_GET, frame->source);
    ta_dynamic_constant(w, TA_VOID);
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_index_instruction(w, TA_OP_LOCAL_GET, frame->source);
    ta_dynamic_constant(w, TA_NULL);
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Cannot destructure undefined or null"))) return false;
    ta_write_byte(w, TA_OP_END);
    return true;
}

/* The object rest: a copy of the source's own enumerable properties
 * without the keys the pattern named. */
static void ta_object_rest(ta_body *body, const ta_pattern_walk *walk, const ta_pattern_frame *frame, uint32_t value)
{
    ta_writer *w = &body->writer;
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
    ta_index_instruction(w, TA_OP_LOCAL_GET, frame->source);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_SPREAD);
    ta_box_value(body, TA_RECORD);
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    for (uint32_t i = 0; i < frame->key_count; ++i) {
        ta_index_instruction(w, TA_OP_LOCAL_GET, value);
        ta_index_instruction(w, TA_OP_LOCAL_GET, walk->keys[frame->first_key + i]);
        ta_integer(w, 1);
        ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_DELETE);
        ta_write_byte(w, TA_OP_DROP);
    }
}

/* A property key of an object pattern, tagged on the operand stack. */
static bool ta_pattern_key(ta_reader *reader, ta_body *body)
{
    ta_token key = ta_peek(reader);
    if (ta_take(reader, "[")) {
        uint8_t type = ta_compile_expression(reader, body);
        if (!type || !ta_expect(reader, "]")) return false;
        ta_box_value(body, type);
        if (ta_object_type(type) || type == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
        return true;
    }
    if (ta_bigint_token(key)) {
        if (!ta_emit_bigint(reader, body, key.text)) return false;
        ta_box_value(body, TA_BIGINT);
    } else if (key.kind == TA_LITERAL_NUMBER) {
        double n;
        if (!ta_parse_number(key.text, TA_NUMBER_SOURCE, &n)) return ta_error(reader, "invalid numeric property name");
        ta_number_constant(&body->writer, n);
        ta_box_value(body, TA_NUMBER);
    } else if (key.kind == TA_WORD || key.kind == TA_LITERAL_STRING) {
        if (!ta_emit_string(reader, body, key)) return false;
        ta_box_value(body, TA_STRING);
    } else return ta_error(reader, "expected a property name in an object pattern");
    ++reader->position;
    return true;
}

/* The token after the target at position: a name, or a nested pattern; in an
 * assignment pattern any expression up to its element's end. */
static uint32_t ta_target_end(const ta_reader *reader, const ta_body *body, uint32_t position)
{
    const ta_tokens *source = reader->source;
    if (position < source->count && ta_pattern_head(source->tokens[position])) {
        uint32_t after = ta_pattern_close(source, position) + 1;
        if (!body->pattern_assigning || after >= source->count) return after;
        ta_token next = source->tokens[after];
        if (ta_is(next, ",") || ta_is(next, "=") || ta_is(next, "]") || ta_is(next, "}")) return after;
    }
    if (!body->pattern_assigning) return position + 1;
    uint32_t depth = 0;
    for (; position < source->count; ++position) {
        ta_token token = source->tokens[position];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        } else if (!depth && (ta_is(token, ",") || ta_is(token, "="))) break;
    }
    return position;
}

/* An assignment pattern's target from start: a name or a member, possibly
 * parenthesized, or a nested pattern. A member's base and key are evaluated
 * now, before its element's value is read (ECMA-262 13.15.5.5, 13.15.5.6). */
static bool ta_prepare_target(ta_reader *reader, ta_body *body, ta_pattern_walk *walk, uint32_t start)
{
    const ta_tokens *source = reader->source;
    uint32_t end = ta_target_end(reader, body, start);
    walk->target = (ta_pattern_target){.name = start};
    if (start < source->count && ta_pattern_head(source->tokens[start]) && ta_pattern_close(source, start) + 1 == end)
        return true;
    uint32_t first = start, last = end;
    while (first + 1 < last && ta_is(source->tokens[first], "(") && ta_pattern_close(source, first) == last - 1) {
        ++first;
        --last;
    }
    if (first >= last) return ta_error(reader, "invalid assignment target");
    if (first + 1 == last && source->tokens[first].identifier) {
        walk->target.name = first;
        return true;
    }
    uint32_t split = 0, depth = 0;
    for (uint32_t i = first; i < last; ++i) {
        ta_token token = source->tokens[i];
        if (ta_is(token, "?.") && !depth) return ta_early_error(reader, "optional chain is not an assignment target");
        if ((ta_is(token, ".") || ta_is(token, "[")) && !depth && i > first) split = i;
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if ((ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) && depth) --depth;
    }
    bool dot = split && ta_is(source->tokens[split], ".");
    if (!split || (dot ? split + 2 != last || source->tokens[split + 1].kind != TA_WORD
                       : ta_pattern_close(source, split) != last - 1))
        return ta_error(reader, "invalid assignment target");
    ta_tokens view = *source;
    view.count = split;
    ta_reader part = *reader;
    part.source = &view;
    part.position = first;
    uint8_t type = ta_compile_expression(&part, body);
    if (!type) return false;
    if (part.position != split) return ta_error(reader, "invalid assignment target");
    ta_box_value(body, type);
    if (!ta_pattern_local(reader, body, &walk->target.object)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, walk->target.object);
    if (dot && ta_private_identifier(source->tokens[split + 1])) { /* o.#x: its private symbol. */
        const ta_binding *name = ta_local(body, source->tokens[split + 1].text);
        if (!name) return ta_early_error(reader, "undeclared private name");
        ta_get_binding(body, name);
        type = TA_DYNAMIC;
    } else if (dot) {
        if (!ta_emit_string(reader, body, source->tokens[split + 1])) return false;
        type = TA_STRING;
    } else {
        view.count = last - 1;
        part.position = split + 1;
        type = ta_compile_expression(&part, body);
        if (!type) return false;
        if (part.position != last - 1) return ta_error(reader, "invalid assignment target");
    }
    ta_box_value(body, type);
    if (!ta_pattern_local(reader, body, &walk->target.key)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, walk->target.key);
    walk->target.member = true;
    return true;
}

/* PutValue of an assignment pattern's element (ECMA-262 13.15.5.5): its
 * value, in the local source, to the target prepared before it was read. */
typedef struct { uint32_t source; const ta_pattern_target *target; } ta_target_store;

static bool ta_store_target(ta_reader *reader, ta_body *body, ta_target_store store)
{
    ta_writer *w = &body->writer;
    if (store.target->member) {
        ta_index_instruction(w, TA_OP_LOCAL_GET, store.target->object);
        ta_index_instruction(w, TA_OP_LOCAL_GET, store.target->key);
        ta_index_instruction(w, TA_OP_LOCAL_GET, store.source);
        ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_WRITE);
        ta_write_byte(w, TA_OP_DROP);
        return true;
    }
    ta_token head = reader->source->tokens[store.target->name];
    ta_reader name = *reader;
    name.position = store.target->name;
    ta_bytes text;
    if (!ta_identifier(&name, &text)) return false;
    if (ta_is(head, "eval") || ta_is(head, "arguments"))
        return ta_early_error(reader, "eval and arguments cannot be assigned in strict code");
    ta_binding location;
    ta_binding *binding = ta_resolve_value(reader, body, head.text, &location);
    if (!binding) {
        if (ta_callable(body->program, reader->source_index, head.text) != UINT32_MAX ||
            !(ta_global_type(head) < 0 || ta_is(head, "globalThis") || ta_is(head, "NaN") ||
              ta_is(head, "undefined") || ta_is(head, "Infinity")))
            return ta_error(reader, "unsupported assignment target");
        uint32_t offset;
        if (!ta_intern_string(reader, body, head, &offset, NULL)) return false;
        ta_global_has(body, offset);
        if (!ta_require_reference(reader, body, head)) return false;
        ta_index_instruction(w, TA_OP_LOCAL_GET, store.source);
        ta_integer(w, offset);
        ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_PUT);
        return true;
    }
    if (!binding->writable) {
        if (!binding->imported) {
            if (binding->cell) {
                ta_get_binding(body, binding);
                ta_write_byte(w, TA_OP_DROP);
            } else ta_check_initialized(body, binding->flag);
        }
        return ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Assignment to a read-only binding"));
    }
    if (!binding->cell && !binding->global && !binding->session && binding->type != TA_DYNAMIC)
        return ta_widen_binding(reader, body, binding, "pattern assignment type mismatch");
    if (binding->cell) ta_index_instruction(w, TA_OP_LOCAL_GET, binding->slot);
    ta_index_instruction(w, TA_OP_LOCAL_GET, store.source);
    ta_set_binding(body, binding);
    return true;
}

/* Bind a name of a declaration's pattern to the value in its local. */
static bool ta_bind_name(ta_reader *reader, ta_body *body, ta_pattern_bind bind)
{
    ta_bytes name;
    if (!ta_identifier(reader, &name)) return false;
    if (ta_equal(name, ta_text("eval")) || ta_equal(name, ta_text("arguments")))
        return ta_early_error(reader, "eval and arguments cannot be bound in strict code");
    ta_writer *w = &body->writer;
    if (bind.kind == TA_PATTERN_MODULE) {
        const ta_module_binding *b = ta_own_binding(body->program, reader->source_index, name);
        if (!b) return ta_error(reader, "missing module binding");
        ta_index_instruction(w, TA_OP_LOCAL_GET, bind.source);
        ta_index_instruction(w, TA_OP_GLOBAL_SET, b->index);
        if (b->flag) {
            ta_integer(w, 1);
            ta_index_instruction(w, TA_OP_GLOBAL_SET, b->flag - 1);
        }
        return true;
    }
    if (bind.kind == TA_PATTERN_VAR) {
        ta_binding location = {.name = name};
        ta_binding *b = ta_var_target(reader, body, &location);
        if (!b) return ta_error(reader, "var conflicts with a lexical binding");
        if (b->cell) ta_index_instruction(w, TA_OP_LOCAL_GET, b->slot);
        ta_index_instruction(w, TA_OP_LOCAL_GET, bind.source);
        ta_set_binding(body, b);
        return true;
    }
    ta_binding *pending = ta_local(body, name);
    bool predeclared = pending && pending->declaration == reader->position;
    bool enclosing = pending && (uint32_t)(pending - body->bindings) < bind.scope;
    if ((pending && !predeclared && !enclosing) ||
        ta_equal(name, ta_text("console")) ||
        (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
        return ta_error(reader, "shadowing is outside the initial profile");
    if (predeclared && !enclosing) {
        if (pending->global) {
            ta_index_instruction(w, TA_OP_LOCAL_GET, bind.source);
            ta_integer(w, pending->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_INITIALIZE_LEXICAL);
        } else {
            ta_index_instruction(w, TA_OP_LOCAL_GET, pending->slot);
            ta_index_instruction(w, TA_OP_LOCAL_GET, bind.source);
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
        }
        return true;
    }
    if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
    ta_binding *b = &body->bindings[body->binding_count++];
    *b = (ta_binding){.name = name, .slot = bind.source, .type = TA_DYNAMIC, .writable = bind.kind != TA_PATTERN_CONST};
    ta_keep_local(body, bind.source); /* The binding's own slot from here to its scope's end. */
    if (!ta_captured(body, name)) return true;
    ta_index_instruction(w, TA_OP_LOCAL_GET, bind.source);
    ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
    return ta_store_cell_local(reader, body, b);
}

static bool ta_push_pattern(ta_reader *reader, ta_body *body, ta_pattern_walk *walk, ta_pattern_frame frame)
{
    if (walk->depth == TA_PATTERN_DEPTH) return ta_error(reader, "pattern nesting exceeds compiler workspace");
    frame.array = ta_is(ta_peek(reader), "[");
    frame.rest = !frame.array && ta_has_rest(reader->source, reader->position);
    frame.first_key = walk->key_count;
    ++reader->position;
    walk->frames[walk->depth++] = frame;
    ta_pattern_frame *top = &walk->frames[walk->depth - 1];
    return top->array ? ta_open_array(reader, body, top) : ta_open_object(reader, body, top);
}

/* The value of one element or property into value, then its default. */
static bool ta_pattern_element(ta_reader *reader, ta_body *body, ta_pattern_walk *walk, uint32_t *value)
{
    ta_pattern_frame *frame = &walk->frames[walk->depth - 1];
    if (!ta_pattern_local(reader, body, value)) return false;
    bool rest = ta_take(reader, "...");
    bool assigning = body->pattern_assigning;
    if ((frame->array || rest) && assigning && !ta_prepare_target(reader, body, walk, reader->position)) return false;
    if (frame->array) {
        if (rest && !ta_iterator_rest(reader, body, frame, *value)) return false;
        if (!rest) ta_iterator_step(body, frame, *value);
    } else if (rest) {
        ta_object_rest(body, walk, frame, *value);
    } else {
        uint32_t key_at = reader->position;
        bool shorthand = ta_peek(reader).kind == TA_WORD && key_at + 1 < reader->source->count &&
            !ta_is(reader->source->tokens[key_at + 1], ":");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, frame->source);
        if (!ta_pattern_key(reader, body)) return false;
        if (frame->rest) {
            uint32_t key;
            if (!ta_pattern_local(reader, body, &key)) return false;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, key);
            walk->keys[walk->key_count++] = key;
            ++frame->key_count;
        }
        if (assigning && !ta_prepare_target(reader, body, walk, shorthand ? key_at : reader->position + 1)) return false;
        ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, *value);
        if (shorthand) reader->position = key_at;
        else if (!ta_expect(reader, ":")) return false;
    }
    return true;
}

/* Evaluate the default after the target when the value is undefined, and
 * return the token after it. */
/* A default: the value in its local is replaced by the initializer's when it is
 * undefined. The reader ends after the initializer. */
typedef struct { uint32_t value, initializer; ta_bytes name; } ta_default_site;

static bool ta_default_value(ta_reader *reader, ta_body *body, ta_default_site site)
{
    ta_writer *w = &body->writer;
    ta_is_undefined(body, site.value);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_I64);
    ++body->labels;
    reader->position = site.initializer;
    ta_bytes initializing = body->initializing;
    if (site.name.length) body->initializing = site.name;
    uint8_t type = ta_compile_expression(reader, body);
    body->initializing = initializing;
    if (!type) return false;
    ta_box_value(body, type);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, site.value);
    ta_write_byte(w, TA_OP_END);
    --body->labels;
    ta_index_instruction(w, TA_OP_LOCAL_SET, site.value);
    return true;
}

static bool ta_pattern_default(ta_reader *reader, ta_body *body, uint32_t value, uint32_t *after)
{
    uint32_t target = reader->position, end = ta_target_end(reader, body, target);
    *after = end;
    if (end >= reader->source->count || !ta_is(reader->source->tokens[end], "=")) return true;
    ta_bytes name = end == target + 1 ? reader->source->tokens[target].text : (ta_bytes){0};
    if (!ta_default_value(reader, body, (ta_default_site){value, end + 1, name})) return false;
    *after = reader->position;
    reader->position = target;
    return true;
}

bool ta_bind_pattern(ta_reader *reader, ta_body *body, ta_pattern_bind bind)
{
    ta_pattern_walk *walk = ta_allocate(body->program->scratch, sizeof *walk, _Alignof(ta_pattern_walk));
    if (!walk) return ta_error(reader, "pattern exceeds compiler workspace");
    walk->depth = walk->key_count = 0;
    walk->target = (ta_pattern_target){0};
    if (!ta_push_pattern(reader, body, walk, (ta_pattern_frame){.source = bind.source})) return false;
    while (walk->depth) {
        ta_pattern_frame *frame = &walk->frames[walk->depth - 1];
        const char *close = frame->array ? "]" : "}";
        if (frame->ended && !ta_is(ta_peek(reader), close)) return ta_early_error(reader, "a rest element must be last");
        if (frame->started && !ta_is(ta_peek(reader), close) && !ta_expect(reader, ",")) return false;
        frame->started = true;
        if (ta_take(reader, close)) {
            if (frame->array && !ta_close_array(reader, body, frame)) return false;
            if (frame->resume) reader->position = frame->resume;
            walk->key_count = frame->first_key;
            --walk->depth;
            continue;
        }
        if (frame->array && ta_is(ta_peek(reader), ",")) {
            uint32_t hole;
            if (!ta_pattern_local(reader, body, &hole)) return false;
            ta_iterator_step(body, frame, hole);
            continue;
        }
        uint32_t value, after;
        bool rest = ta_is(ta_peek(reader), "...");
        if (!ta_pattern_element(reader, body, walk, &value)) return false;
        if (rest) {
            uint32_t end = ta_target_end(reader, body, reader->position);
            if ((!frame->array && ta_pattern_head(ta_peek(reader))) || (end < reader->source->count && ta_is(reader->source->tokens[end], "=")))
                return ta_error(reader, "a rest element binds one name and has no default");
            frame->ended = true;
        }
        if (!ta_pattern_default(reader, body, value, &after)) return false;
        if (ta_pattern_head(ta_peek(reader)) && !walk->target.member) {
            if (!ta_push_pattern(reader, body, walk, (ta_pattern_frame){.source = value, .resume = after})) return false;
            continue;
        }
        if (bind.kind == TA_PATTERN_ASSIGN) {
            if (!ta_store_target(reader, body, (ta_target_store){value, &walk->target})) return false;
        } else if (!ta_bind_name(reader, body, (ta_pattern_bind){value, bind.kind, bind.scope})) return false;
        reader->position = after;
    }
    return true;
}

bool ta_assignment_pattern_at(const ta_reader *reader)
{
    const ta_tokens *source = reader->source;
    if (reader->position >= source->count || !ta_pattern_head(source->tokens[reader->position])) return false;
    uint32_t after = ta_pattern_close(source, reader->position) + 1;
    return after < source->count && ta_is(source->tokens[after], "=");
}

uint8_t ta_assign_pattern(ta_reader *reader, ta_body *body)
{
    uint32_t pattern = reader->position;
    reader->position = ta_pattern_close(reader->source, pattern) + 2;
    uint8_t type = ta_compile_expression(reader, body);
    if (!type) return 0;
    ta_box_value(body, type);
    uint32_t source;
    if (!ta_pattern_local(reader, body, &source)) return 0;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, source);
    uint32_t after = reader->position;
    reader->position = pattern;
    bool assigning = body->pattern_assigning;
    body->pattern_assigning = true;
    bool bound = ta_bind_pattern(reader, body, (ta_pattern_bind){source, TA_PATTERN_ASSIGN, 0});
    body->pattern_assigning = assigning;
    if (!bound) return 0;
    reader->position = after;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, source);
    return TA_DYNAMIC;
}

/* A for-in or for-of head's left-hand side that is not a declaration
 * (ECMA-262 14.7.5.7, lhsKind assignment): the value in the local source
 * to a name, a member or a pattern. The reader's tokens end before in or of;
 * a member's base and key are evaluated after the value was read. */
bool ta_assign_head(ta_reader *reader, ta_body *body, uint32_t source)
{
    ta_pattern_walk *walk = ta_allocate(body->program->scratch, sizeof *walk, _Alignof(ta_pattern_walk));
    if (!walk) return ta_error(reader, "pattern exceeds compiler workspace");
    bool assigning = body->pattern_assigning;
    body->pattern_assigning = true;
    uint32_t start = reader->position;
    bool stored = ta_prepare_target(reader, body, walk, start);
    if (stored && !walk->target.member && ta_pattern_head(reader->source->tokens[walk->target.name]))
        stored = ta_bind_pattern(reader, body, (ta_pattern_bind){source, TA_PATTERN_ASSIGN, 0});
    else if (stored)
        stored = ta_store_target(reader, body, (ta_target_store){source, &walk->target});
    body->pattern_assigning = assigning;
    reader->position = reader->source->count;
    return stored;
}

/* A declarator whose target is a pattern: the initializer, then the names. */
bool ta_declare_pattern(ta_reader *reader, ta_body *body, uint8_t kind)
{
    uint32_t pattern = reader->position;
    reader->position = ta_pattern_close(reader->source, pattern) + 1;
    if (reader->position > reader->source->count) return ta_error(reader, "unterminated pattern");
    (void)ta_annotation(reader, 0, NULL);
    if (!ta_expect(reader, "=")) return false;
    uint8_t type = ta_compile_expression(reader, body);
    if (!type) return false;
    ta_box_value(body, type);
    uint32_t source;
    if (!ta_pattern_local(reader, body, &source)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, source);
    uint32_t after = reader->position;
    reader->position = pattern;
    if (!ta_bind_pattern(reader, body, (ta_pattern_bind){source, kind, 0})) return false;
    reader->position = after;
    return true;
}

/* Whether the pattern opening at open binds name: a name in an array
 * pattern, a shorthand property, a property's value or a rest element;
 * not a property key, an initializer or a computed key. */
bool ta_pattern_binds(const ta_tokens *source, uint32_t open, ta_bytes name)
{
    bool object[TA_PATTERN_DEPTH];
    uint32_t depth = 0, close = ta_pattern_close(source, open);
    for (uint32_t i = open; i <= close && i < source->count; ++i) {
        ta_token token = source->tokens[i];
        bool after_colon = i > open && (ta_is(source->tokens[i - 1], ":") || ta_is(source->tokens[i - 1], "..."));
        if (ta_pattern_head(token)) {
            if (depth && object[depth - 1] && !after_colon) { i = ta_pattern_close(source, i); continue; } /* [key] */
            if (depth == TA_PATTERN_DEPTH) return false;
            object[depth++] = ta_is(token, "{");
        } else if (ta_is(token, "]") || ta_is(token, "}")) {
            if (depth) --depth;
        } else if (ta_is(token, "=")) {
            for (uint32_t nested = 0; i + 1 < source->count; ++i) {
                ta_token next = source->tokens[i + 1];
                if (!nested && (ta_is(next, ",") || ta_is(next, "]") || ta_is(next, "}"))) break;
                if (ta_is(next, "(") || ta_is(next, "[") || ta_is(next, "{")) ++nested;
                else if (ta_is(next, ")") || ta_is(next, "]") || ta_is(next, "}")) --nested;
            }
        } else if (token.kind == TA_WORD && depth && ta_equal(token.text, name)) {
            bool key = object[depth - 1] && !after_colon && i + 1 < source->count && ta_is(source->tokens[i + 1], ":");
            if (!key) return true;
        }
    }
    return false;
}

static ta_parameter_form *ta_parameter_forms(ta_reader *reader, ta_function *function)
{
    if (!function->parameter_forms) {
        size_t bytes = TA_SOURCE_PARAMETERS * sizeof *function->parameter_forms;
        function->parameter_forms = ta_allocate(&reader->compilation->arena, bytes, _Alignof(ta_parameter_form));
        if (!function->parameter_forms) {
            ta_error(reader, "parameter forms exceed workspace");
            return NULL;
        }
        ta_zero(function->parameter_forms, bytes);
    }
    return function->parameter_forms;
}

/* One formal parameter's target: a name, a pattern, or a rest element of either. */
bool ta_parameter_target(ta_reader *reader, ta_function *function, uint32_t index)
{
    if (index == 0) function->parameter_head = reader->position;
    if (function->rest_parameter) return ta_early_error(reader, "a rest parameter must be last");
    if (ta_take(reader, "...")) function->rest_parameter = (uint8_t)(index + 1);
    if (!ta_pattern_head(ta_peek(reader))) return ta_identifier(reader, &function->parameters[index]);
    ta_parameter_form *forms = ta_parameter_forms(reader, function);
    if (!forms) return false;
    forms[index].pattern = reader->position + 1;
    function->parameters[index] = (ta_bytes){0};
    reader->position = ta_pattern_close(reader->source, reader->position) + 1;
    return reader->position <= reader->source->count || ta_error(reader, "unterminated pattern");
}

/* A formal parameter's initializer, after its annotation: recorded and skipped. */
bool ta_parameter_initializer(ta_reader *reader, ta_function *function, uint32_t index)
{
    if (function->rest_parameter == index + 1) {
        if (ta_is(ta_peek(reader), "=")) return ta_early_error(reader, "a rest parameter has no initializer");
        return ta_is(ta_peek(reader), ")") || ta_early_error(reader, "a rest parameter must be last");
    }
    if (!ta_take(reader, "=")) return true;
    ta_parameter_form *forms = ta_parameter_forms(reader, function);
    if (!forms) return false;
    forms[index].initializer = reader->position + 1;
    for (uint32_t depth = 0; reader->position < reader->source->count; ++reader->position) {
        ta_token token = ta_peek(reader);
        if (!depth && (ta_is(token, ",") || ta_is(token, ")"))) return true;
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) --depth;
    }
    return ta_error(reader, "unterminated parameter initializer");
}

/* Whether every parameter is a plain name, so a call may pass them directly. */
bool ta_plain_parameters(const ta_function *function)
{
    return !function->parameter_forms && !function->rest_parameter && !function->names_arguments;
}

/* Whether the code of a non-arrow function names arguments: its parameter list and body,
 * its arrows included, other functions not. */
static bool ta_names_arguments(const ta_program *program, const ta_function *function)
{
    const ta_tokens *source = program->sources[function->source];
    uint32_t first = function->parameter_forms ? function->parameter_head : function->body;
    for (uint32_t i = first; i < function->end && i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (token.closure && !program->closures[token.closure - 1]->arrow) {
            i = program->closures[token.closure - 1]->after - 1;
            continue;
        }
        if (token.identifier && ta_is(token, "arguments") && (i == first || !ta_is(source->tokens[i - 1], ".")))
            return true;
    }
    return false;
}

/* Marks the functions that make an arguments object, once the closures are known. */
bool ta_mark_arguments(ta_program *program)
{
    for (uint32_t i = 0; i < program->definitions; ++i) {
        ta_function *function = &program->functions[i];
        if (i + 1 != program->start_function && i + 1 != program->module_body && !function->script)
            function->names_arguments = ta_names_arguments(program, function);
    }
    for (uint32_t i = 0; i < program->closure_count; ++i) {
        ta_lexical *closure = program->closures[i];
        if (!closure->arrow && !closure->initializer && !closure->static_block)
            closure->source.names_arguments = ta_names_arguments(program, &closure->source);
    }
    return true;
}

/* The function's length: the parameters before the first initializer or rest. */
uint32_t ta_parameter_length(const ta_function *function)
{
    for (uint32_t i = 0; i < function->parameter_count; ++i)
        if (function->rest_parameter == i + 1 || (function->parameter_forms && function->parameter_forms[i].initializer)) return i;
    return function->parameter_count;
}

/* The supplied lanes of a generic frame, from first, appended to the array in list. */
static void ta_append_lanes(ta_body *body, uint32_t list, uint32_t first)
{
    ta_writer *w = &body->writer;
    uint32_t arity = body->program->arity;
    for (uint32_t lane = first; lane < arity; ++lane) {
        ta_index_instruction(w, TA_OP_LOCAL_GET, arity + 3);
        ta_integer(w, lane);
        ta_write_byte(w, TA_OP_I32_GT_S);
        ta_empty_block(w, TA_OP_IF);
        ta_index_instruction(w, TA_OP_LOCAL_GET, list);
        ta_index_instruction(w, TA_OP_LOCAL_GET, lane + 1);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        ta_write_byte(w, TA_OP_DROP);
        ta_write_byte(w, TA_OP_END);
    }
}

/* A rest parameter's array, from the call's lanes past the declared ones and
 * the supplied count (the generic frame); a direct entry has none. */
static bool ta_rest_array(ta_reader *reader, ta_body *body, uint32_t index)
{
    ta_writer *w = &body->writer;
    uint32_t list = ta_temporary_local(body, TA_ARRAY);
    if (list == UINT32_MAX) return ta_error(reader, "rest parameter exceeds local limit");
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    ta_index_instruction(w, TA_OP_LOCAL_SET, list);
    if (body->generic_source) ta_append_lanes(body, list, index);
    ta_index_instruction(w, TA_OP_LOCAL_GET, list);
    ta_box_value(body, TA_ARRAY);
    ta_index_instruction(w, TA_OP_LOCAL_SET, index + (body->generic_source != NULL));
    return true;
}

/* The unmapped arguments object (d-rest-arguments): the supplied lanes of a generic
 * frame, or a direct entry's parameters, in an array the runtime makes the object,
 * bound as the function's arguments before its parameters are initialized. */
static bool ta_arguments_object(ta_reader *reader, ta_body *body, const ta_function *source)
{
    ta_writer *w = &body->writer;
    uint32_t list = ta_temporary_local(body, TA_ARRAY), slot = ta_temporary_local(body, TA_DYNAMIC);
    if (list == UINT32_MAX || slot == UINT32_MAX) return ta_error(reader, "arguments exceeds local limit");
    if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    ta_index_instruction(w, TA_OP_LOCAL_SET, list);
    if (body->generic_source) ta_append_lanes(body, list, 0);
    for (uint32_t i = 0; !body->generic_source && i < source->parameter_count; ++i) {
        uint8_t type = body->function->parameter_types[i];
        ta_index_instruction(w, TA_OP_LOCAL_GET, list);
        if (type != TA_VOID) ta_index_instruction(w, TA_OP_LOCAL_GET, i);
        ta_box_value(body, type);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        ta_write_byte(w, TA_OP_DROP);
    }
    ta_index_instruction(w, TA_OP_LOCAL_GET, list);
    ta_call_intrinsic(body, TA_INTRINSIC_ARGUMENTS_FROM_ARRAY);
    ta_index_instruction(w, TA_OP_LOCAL_SET, slot);
    body->bindings[body->binding_count++] = (ta_binding){.name = ta_text("arguments"), .slot = slot, .type = TA_DYNAMIC};
    return true;
}

/* The parameters past plain names, in order (ECMA-262 10.2.11): a rest
 * parameter's array, an initializer when the argument is undefined, then a
 * pattern's names, bound as the function's own. */
/* Whether a function body's directive prologue says "use strict". */
static bool ta_strict_directive(const ta_reader *reader, const ta_function *source)
{
    const ta_tokens *tokens = reader->source;
    for (uint32_t i = source->body; i < source->end && tokens->tokens[i].kind == TA_LITERAL_STRING; ++i) {
        ta_token directive = tokens->tokens[i];
        ta_reader end = *reader;
        end.position = i + 1;
        bool semi = i + 1 < source->end && ta_is(tokens->tokens[i + 1], ";");
        if (!semi && i + 1 < source->end && !ta_line_break(&end)) break;
        if (ta_is(directive, "\"use strict\"") || ta_is(directive, "'use strict'")) return true;
        if (semi) ++i;
    }
    return false;
}

/* Whether a parameter, a plain name or one a pattern binds, is named name. */
static bool ta_parameter_named(const ta_reader *reader, const ta_function *source, ta_bytes name)
{
    for (uint32_t i = 0; i < source->parameter_count; ++i) {
        if (ta_equal(source->parameters[i], name)) return true;
        uint32_t pattern = source->parameter_forms ? source->parameter_forms[i].pattern : 0;
        if (pattern && ta_pattern_binds(reader->source, pattern - 1, name)) return true;
    }
    return false;
}

/* With a closure in its parameters, a function's body var or function declaration of a
 * parameter's name is a second binding, in the body's own environment (ECMA-262 10.2.11, step 28):
 * the closure keeps the parameter's. One binding serves both here, so that is refused. */
static bool ta_parameter_environment(ta_reader *reader, const ta_body *body, const ta_function *source)
{
    const ta_token *tokens = reader->source->tokens;
    const ta_program *program = body->program;
    bool closure = false;
    for (uint32_t i = source->parameter_head; i < source->body && !closure; ++i) closure = tokens[i].closure != 0;
    if (!closure) return true;
    for (uint32_t i = source->body; i < source->end; ++i) {
        ta_token token = tokens[i];
        ta_bytes name = {0};
        if (token.form == TA_FORM_DECLARATION && token.closure) name = program->closures[token.closure - 1]->source.name;
        else if (token.function_var && !ta_pattern_head(token)) name = token.text;
        if (token.closure) i = program->closures[token.closure - 1]->after - 1;
        if (name.length && ta_parameter_named(reader, source, name))
            return ta_error(reader, "a body declaration of a parameter's name beside a closure in the parameters");
    }
    return true;
}

bool ta_parameter_prologue(ta_reader *reader, ta_body *body, const ta_function *source)
{
    if (ta_plain_parameters(source)) return true;
    if (source->parameter_forms && !ta_parameter_environment(reader, body, source)) return false;
    if (source->names_arguments && (!ta_arguments_object(reader, body, source) ||
                                    !ta_cell_if_captured(reader, body, &body->bindings[body->binding_count - 1]))) return false;
    if ((source->parameter_forms || source->rest_parameter) && (!body->lexical || !body->lexical->expression) &&
        ta_strict_directive(reader, source))
        return ta_early_error(reader, "a function with non-simple parameters cannot say \"use strict\"");
    uint32_t position = reader->position;
    for (uint32_t i = 0; i < source->parameter_count; ++i) {
        uint32_t slot = i + (body->generic_source != NULL);
        ta_parameter_form form = source->parameter_forms ? source->parameter_forms[i] : (ta_parameter_form){0};
        if (source->rest_parameter == i + 1 && !ta_rest_array(reader, body, i)) return false;
        if (form.initializer &&
            !ta_default_value(reader, body, (ta_default_site){slot, form.initializer - 1, source->parameters[i]})) return false;
        if (form.pattern) {
            reader->position = form.pattern - 1;
            if (!ta_bind_pattern(reader, body, (ta_pattern_bind){slot, TA_PATTERN_LET, 0})) return false;
        }
        /* A closure in a later initializer may capture it: its cell exists before that runs. */
        ta_binding *bound = source->parameters[i].length ? ta_local(body, source->parameters[i]) : NULL;
        if (bound && !ta_cell_if_captured(reader, body, bound)) return false;
    }
    reader->position = position;
    return true;
}
