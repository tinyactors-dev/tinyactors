/* Lowering of control flow: for-of and for loops, switch tables, blocks, try and catch, scopes and
 * function bodies. */
#include "compiler-internal.h"
typedef struct {
    uint32_t binding_count;
    uint32_t body_bindings;
    uint32_t update_start;
    uint32_t update_end;
    ta_scope_kind kind;
    ta_cleanup cleanup;
    ta_loop loop;
    bool returns;
    bool first_returns;
    uint8_t try_clauses;
    bool single; /* Close when one complete statement has been emitted. */
    bool closes; /* A for-of over a value that may follow the iteration protocol. */
    ta_iterator_slots record; /* Its iterator and next method, once cursor is -1. */
    uint32_t cursor; /* i32 local: the built-in iterator; 0 before GetIterator, then -1, and -2 while the body runs (TA_ITER_PROTOCOL). */
    bool guards; /* return and throw reach IteratorClose through cleanup (not in a generator). */
    uint32_t source; /* Its value, for GetIterator. */
    bool awaits; /* for await (14.7.5): GetIterator's async form, each result awaited. */
    uint32_t sync; /* i32 local of a for await: its iterator came from @@iterator (CreateAsyncFromSyncIterator). */
    uint32_t live_temporaries; /* The body's live temporaries when the statement began. */
} ta_scope;

/* The token of a for head's keyword (in or of) at the top level, before a
 * semicolon or the closing parenthesis; UINT32_MAX when there is none. A
 * property name (x.of) is not the keyword. */
static uint32_t ta_head_keyword(const ta_reader *reader, const char *keyword)
{
    const ta_token *tokens = reader->source->tokens;
    for (uint32_t i = reader->position, depth = 0; i < reader->source->count; ++i) {
        if (ta_is(tokens[i], "(") || ta_is(tokens[i], "[") || ta_is(tokens[i], "{")) ++depth;
        else if (ta_is(tokens[i], ")") || ta_is(tokens[i], "]") || ta_is(tokens[i], "}")) {
            if (!depth) break;
            --depth;
        } else if (!depth && ta_is(tokens[i], ";")) break;
        else if (!depth && i > reader->position && ta_is(tokens[i], keyword) && !ta_is(tokens[i - 1], ".") &&
                 (tokens[i - 1].kind == TA_WORD || ta_is(tokens[i - 1], ")") || ta_is(tokens[i - 1], "]") || ta_is(tokens[i - 1], "}")))
            return i;
    }
    return UINT32_MAX;
}

/* A head that is not a declaration: its target is the tokens from start
 * to the keyword at end, and the value is in the local source. */
typedef struct { uint32_t start, end, source; } ta_head_assignment;

static bool ta_head_target(const ta_reader *reader, ta_body *body, ta_head_assignment head)
{
    ta_tokens tokens = *reader->source;
    tokens.count = head.end;
    ta_reader target = *reader;
    target.source = &tokens;
    target.position = head.start;
    return ta_assign_head(&target, body, head.source);
}

/* A for-of over a dynamic value, with the value on the stack: a block whose
 * end follows IteratorClose, so that the loop's normal end skips it (the
 * caller opens it once it has stored the iterator); then the built-in iterator of a string, an array, a collection or an iterator,
 * or 0, left on the stack (TA_ITER_PROTOCOL). With 0 the loop's first step
 * ends, and the end runs GetIterator (ECMA-262 7.4.3): a built-in iterable
 * pays no test before its end. */
static void ta_open_try(ta_body *body);

static bool ta_open_protocol(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    ta_function *fn = body->function;
    scope->source = ta_frame_local(fn, TA_DYNAMIC);
    scope->record = (ta_iterator_slots){ta_frame_local(fn, TA_DYNAMIC), ta_frame_local(fn, TA_DYNAMIC), false};
    scope->guards = true;
    if (scope->guards) scope->cleanup = (ta_cleanup){.parent = body->cleanup, .value = ta_frame_local(fn, TA_DYNAMIC),
                                                    .kind = ta_frame_local(fn, TA_BOOLEAN)};
    if (scope->source == UINT32_MAX || scope->record.iterator == UINT32_MAX || scope->record.method == UINT32_MAX ||
        (scope->guards && (scope->cleanup.value == UINT32_MAX || scope->cleanup.kind == UINT32_MAX)))
        return ta_error(reader, "for-of exceeds local limit");
    scope->closes = true;
    scope->record.awaits = scope->awaits;
    ta_writer *w = &body->writer;
    if (scope->awaits) {
        /* A for await takes no built-in iterator: its first step runs GetIterator. */
        scope->sync = ta_frame_local(fn, TA_BOOLEAN);
        if (scope->sync == UINT32_MAX) return ta_error(reader, "for-of exceeds local limit");
        ta_index_instruction(w, TA_OP_LOCAL_SET, scope->source);
        ta_integer(w, 0);
        return true;
    }
    ta_index_instruction(w, TA_OP_LOCAL_TEE, scope->source);
    ta_integer(w, TA_ITER_PROTOCOL);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_MAKE);
    return true;
}

/* A for await's Await of next's result, which a sync iterator's next does not take. */
static void ta_await_unless_sync(ta_body *body, const ta_scope *scope, uint32_t result)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_SET, result);
    ta_index_instruction(w, TA_OP_LOCAL_GET, scope->sync);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, result);
    ta_await_value(body);
    ta_index_instruction(w, TA_OP_LOCAL_SET, result);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, result);
}

/* One step of a for-of that may follow the protocol: IteratorStep and
 * IteratorValue into cursor.method's local (here the value), or the built-in
 * iterator's step. A done result leaves the loop past IteratorClose. */
static void ta_protocol_step(ta_body *body, const ta_scope *scope, ta_iterator_slots cursor)
{
    ta_writer *w = &body->writer;
    /* Nothing comes between the loop and the step: a register block takes
     * the guarded ITER_STEP only at its start. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, cursor.iterator);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_STEP);
    ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.method); /* The shape the register blocks take. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, cursor.method);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(0)); /* End is distinct from a yielded undefined. */
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_empty_block(w, TA_OP_IF); /* ended */
    /* A built-in iterator's handle is at least 1: its end costs one register
     * block, once per loop (an f64 compare fuses, an i32 one does not). */
    ta_index_instruction(w, TA_OP_LOCAL_GET, cursor.iterator);
    ta_write_byte(w, TA_OP_F64_CONVERT_I32_S);
    ta_number_constant(w, 1);
    ta_write_byte(w, TA_OP_F64_GE);
    ta_index_instruction(w, TA_OP_BR_IF, 2); /* ended, loop, stop */
    ta_index_instruction(w, TA_OP_LOCAL_GET, cursor.iterator);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF); /* the value is not built-in iterable: GetIterator */
    if (cursor.awaits) {
        /* GetIterator(obj, async) (7.4.3): @@asyncIterator, or else @@iterator's iterator, whose
         * results the loop awaits as CreateAsyncFromSyncIterator would. */
        ta_read_protocol_property(body, scope->source, ta_tag_prefix(TA_SYMBOL) | (uint32_t)TA_WELL_KNOWN_ASYNCITERATOR);
        ta_index_instruction(w, TA_OP_LOCAL_TEE, scope->record.method);
        ta_dynamic_constant(w, TA_VOID);
        ta_write_byte(w, TA_OP_I64_EQ);
        ta_index_instruction(w, TA_OP_LOCAL_GET, scope->record.method);
        ta_dynamic_constant(w, TA_NULL);
        ta_write_byte(w, TA_OP_I64_EQ);
        ta_write_byte(w, TA_OP_I32_OR);
        ta_index_instruction(w, TA_OP_LOCAL_TEE, scope->sync);
        ta_empty_block(w, TA_OP_IF);
    }
    ta_read_protocol_property(body, scope->source, ta_tag_prefix(TA_SYMBOL) | (uint32_t)TA_WELL_KNOWN_ITERATOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, scope->record.method);
    if (cursor.awaits) ta_write_byte(w, TA_OP_END);
    ta_dispatch_no_arguments(body, scope->source, scope->record.method);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, scope->record.iterator);
    ta_read_protocol_property(body, scope->record.iterator, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, scope->record.method);
    ta_integer(w, UINT32_MAX); /* -1 */
    ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.iterator);
    ta_write_byte(w, TA_OP_END);
    ta_integer(w, UINT32_MAX); /* -1: an error from next, done or value leaves the iterator open. */
    ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.iterator);
    ta_dispatch_no_arguments(body, scope->record.iterator, scope->record.method);
    if (cursor.awaits) ta_await_unless_sync(body, scope, cursor.method);
    ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.method);
    ta_read_protocol_property(body, cursor.method, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_DONE);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    /* ended, loop, stop, then the try region's try_table, i64 block and block and the cleanup block, then after. */
    ta_index_instruction(w, TA_OP_BR_IF, scope->guards ? 7 : 3);
    ta_read_protocol_property(body, cursor.method, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_VALUE);
    if (cursor.awaits) {
        /* The async-from-sync iterator awaits the value (27.1.6.4). */
        ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.method);
        ta_index_instruction(w, TA_OP_LOCAL_GET, scope->sync);
        ta_empty_block(w, TA_OP_IF);
        ta_index_instruction(w, TA_OP_LOCAL_GET, cursor.method);
        ta_await_value(body);
        ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.method);
        ta_write_byte(w, TA_OP_END);
    } else ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.method);
    ta_integer(w, UINT32_MAX - 1); /* -2: the body runs */
    ta_index_instruction(w, TA_OP_LOCAL_SET, cursor.iterator);
    ta_write_byte(w, TA_OP_END);

}

/* A lexical loop head's names are in their temporal dead zone while the head's expression runs
 * (ECMA-262 14.7.5.6, ForIn/OfHeadEvaluation's TDZ). A name that shadows a binding of an
 * enclosing scope would read that binding there, so a head whose expression (or a function in
 * it) mentions such a name is refused. The reader is at the expression; names are the binding's
 * tokens [first, after). */
typedef struct { uint32_t first, after; } ta_head_names;

static bool ta_head_shadowing(ta_reader *reader, ta_body *body, ta_head_names names)
{
    const ta_tokens *source = reader->source;
    for (uint32_t name = names.first; name < names.after; ++name) {
        ta_token token = source->tokens[name];
        if (!token.identifier || !ta_local(body, token.text)) continue;
        for (uint32_t i = reader->position, depth = 0; i < source->count; ++i) {
            ta_token read = source->tokens[i];
            if (ta_is(read, "(") || ta_is(read, "[") || ta_is(read, "{")) ++depth;
            else if (ta_is(read, ")") || ta_is(read, "]") || ta_is(read, "}")) {
                if (!depth) break;
                --depth;
            } else if (read.identifier && ta_equal(read.text, token.text) &&
                       (i == 0 || !ta_is(source->tokens[i - 1], "."))) {
                ta_reader at = *reader;
                at.position = i;
                return ta_error(&at, "a loop head that reads a name its binding shadows");
            }
        }
    }
    return true;
}

/* Built-in arrays and strings have no iterator return hook. The two
 * iterator slots can live directly in the frame and survive a yield.
 * No IteratorResult objects escape this loop. */
static bool ta_for_of(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    ta_head_assignment assignment = {0}; /* end is nonzero for a head that is not a declaration. */
    ta_token first = ta_peek(reader);
    if (!ta_is(first, "var") && !ta_is(first, "let") && !ta_is(first, "const")) {
        assignment = (ta_head_assignment){reader->position, ta_head_keyword(reader, "of"), 0};
        if (assignment.end == UINT32_MAX) return ta_error(reader, "expected of");
        /* ForInOfStatement's lookahead: for (async of is not a for-of head, for await (async of is (ECMA-262 14.7.5). */
        if (!scope->awaits && assignment.end == reader->position + 1 && ta_is(first, "async")) return ta_error(reader, "async cannot begin a for-of head");
        reader->position = assignment.end;
    }
    bool shared = !assignment.end && ta_take(reader, "var");
    bool writable = shared || assignment.end != 0 || ta_take(reader, "let");
    if (!writable && !ta_expect(reader, "const")) return false;
    ta_bytes name = {0};
    ta_binding *hoisted = NULL;
    uint32_t pattern = 0; /* One past the pattern's opening token, or 0 for a single name. */
    ta_head_names names = {reader->position, reader->position};
    if (assignment.end) {
        if (!ta_expect(reader, "of")) return false;
    } else if (ta_pattern_head(ta_peek(reader))) {
        pattern = reader->position + 1;
        reader->position = ta_pattern_close(reader->source, reader->position) + 1;
        names.after = reader->position;
        if (!ta_expect(reader, "of")) return false;
    } else {
        if (!ta_identifier(reader, &name) || !ta_expect(reader, "of")) return false;
        names.after = names.first + 1;
        hoisted = ta_local(body, name);
        if ((shared && (!hoisted || hoisted->declaration != UINT32_MAX)) ||
        ta_equal(name, ta_text("console")) || (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
            return ta_error(reader, "shadowing is outside the initial profile");
    }
    if (!shared && !ta_head_shadowing(reader, body, names)) return false;
    uint32_t scope_base = body->binding_count;
    if (!shared && !pattern) body->initializing = name;
    uint8_t type = ta_compile_expression(reader, body);
    body->initializing = (ta_bytes){0};
    if (!ta_expect(reader, ")")) return false;
    bool indexed = !scope->awaits && (type == TA_ARRAY || type == TA_STRING);
    /* A dynamic value takes the built-in iterator when it is a string, an
     * array or a collection, and the iteration protocol otherwise, as an
     * object does. */
    bool protocol = scope->awaits || type == TA_DYNAMIC || (ta_object_type(type) && !indexed && type != TA_ITERATOR && !ta_collection_type(type));
    if (!indexed && type != TA_ITERATOR && !protocol && !ta_collection_type(type))
        return ta_error(reader, "for-of requires an iterable");
    if (protocol) ta_box_value(body, type);
    if (!indexed && type != TA_ITERATOR && !protocol) {
        ta_box_value(body, type);
        ta_integer(&body->writer, TA_ITER_DEFAULT);
        ta_call_intrinsic(body, TA_INTRINSIC_ITER_MAKE);
    }
    ta_function *fn = body->function;
    unsigned receiver = fn->parameter_count + fn->local_count;
    if (receiver > TA_MAX_LOCALS - (indexed ? 3u : 2u)) return ta_error(reader, "for-of exceeds local limit");
    unsigned index = receiver + 1, value = receiver + (indexed ? 2 : 1);
    uint8_t value_type = indexed && type == TA_STRING ? TA_STRING : TA_DYNAMIC;
    fn->local_types[fn->local_count++] = indexed ? type : TA_ITERATOR;
    if (indexed) fn->local_types[fn->local_count++] = TA_NUMBER;
    fn->local_types[fn->local_count++] = value_type;
    if (!shared && !pattern && !assignment.end) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many loop bindings");
        body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = value, .type = value_type, .writable = writable};
    }
    scope->body_bindings = body->binding_count;
    if (protocol) {
        scope->cursor = receiver;
        if (!ta_open_protocol(reader, body, scope)) return false;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
        ta_open_label(body, TA_OP_BLOCK); /* after IteratorClose */
        if (scope->guards) {
            /* return and throw from the body (or the head's binding) reach
             * IteratorClose at the end of the cleanup block, as a finally. */
            body->program->exception_tag = true;
            scope->cleanup.label = body->labels + 1;
            ta_open_label(body, TA_OP_BLOCK);
            ta_open_try(body);
        }
    } else ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
    if (indexed) {
        ta_number_constant(&body->writer, 0);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, index);
    }
    ta_open_label(body, TA_OP_BLOCK);
    ta_open_label(body, TA_OP_LOOP);
    if (indexed) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, index);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
        ta_call_intrinsic(body, type == TA_ARRAY ? TA_INTRINSIC_ARRAY_LENGTH : TA_INTRINSIC_STRING_LENGTH);
        if (type == TA_STRING) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
        ta_write_byte(&body->writer, TA_OP_F64_GE);
        ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, index);
        ta_call_intrinsic(body, type == TA_ARRAY ? TA_INTRINSIC_ARRAY_READ : TA_INTRINSIC_STRING_ITER_ELEMENT);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, value);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, index);
        if (type == TA_ARRAY) ta_number_constant(&body->writer, 1);
        else {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
            ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
        }
        ta_write_byte(&body->writer, TA_OP_F64_ADD);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, index);
    } else if (protocol) {
        ta_protocol_step(body, scope, (ta_iterator_slots){receiver, value, scope->awaits});
    } else ta_loop_iterator_value(body, receiver, value);
    if (pattern || assignment.end) {
        /* Each iteration binds the pattern's names afresh from the value, or assigns it. */
        uint32_t source = value;
        if (value_type != TA_DYNAMIC) {
            source = ta_temporary_local(body, TA_DYNAMIC);
            if (source == UINT32_MAX) return ta_error(reader, "for-of exceeds local limit");
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
            ta_box_value(body, value_type);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, source);
        }
        if (assignment.end) {
            assignment.source = source;
            if (!ta_head_target(reader, body, assignment)) return false;
            ta_open_label(body, TA_OP_BLOCK);
            return true;
        }
        uint32_t after = reader->position;
        reader->position = pattern - 1;
        uint8_t kind = shared ? TA_PATTERN_VAR : writable ? TA_PATTERN_LET : TA_PATTERN_CONST;
        if (!ta_bind_pattern(reader, body, (ta_pattern_bind){source, kind, shared ? 0 : scope_base})) return false;
        reader->position = after;
        scope->body_bindings = body->binding_count;
    } else if (shared) {
        if (hoisted->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, hoisted->slot);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
        ta_box_value(body, value_type);
        ta_set_binding(body, hoisted);
    } else if (ta_captured(body, name)) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
        ta_box_value(body, value_type);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(reader, body, &body->bindings[body->binding_count - 1])) return false;
    }
    ta_open_label(body, TA_OP_BLOCK); /* continue uses the consumed cursor. */
    return true;
}


/* A for-let initializer and each iteration have distinct environments.
 * Only captured writable bindings require a new runtime cell. */
static void ta_next_iteration(ta_body *body, const ta_scope *scope)
{
    for (uint32_t i = scope->binding_count; i < scope->body_bindings; ++i) {
        const ta_binding *b = &body->bindings[i];
        if (!b->cell || !b->writable) continue;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_READ);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, b->slot);
    }
}

typedef struct { uint32_t receiver, object, names, index, key, cursor; } ta_for_in_slots;

static void ta_null_test(ta_body *body, uint32_t slot)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NULL));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
}

/* Find the next key the loop visits and leave it in the key slot, or leave
 * the loop. A key is visited when it is still an own enumerable property of
 * the object that listed it, and no object between the receiver and that one
 * has it as an own property (which shadows it, enumerable or not). */
static void ta_for_in_next_key(ta_body *body, const ta_for_in_slots *slots)
{
    ta_writer *writer = &body->writer;
    ta_open_label(body, TA_OP_BLOCK); /* found */
    ta_open_label(body, TA_OP_LOOP); /* scan */
    ta_null_test(body, slots->object);
    ta_index_instruction(writer, TA_OP_BR_IF, 3); /* scan, found, next, stop */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->index);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->names);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_LENGTH);
    ta_write_byte(writer, TA_OP_F64_GE);
    ta_open_label(body, TA_OP_IF); /* the object's names are done: up the chain */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->object);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_PROTOTYPE);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->object);
    ta_null_test(body, slots->object);
    ta_index_instruction(writer, TA_OP_BR_IF, 4); /* if, scan, found, next, stop */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->object);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_NAMES);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->names);
    ta_number_constant(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->index);
    ta_index_instruction(writer, TA_OP_BR, 1);
    ta_close_label(body);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->names);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->index);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_READ);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->key);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->index);
    ta_number_constant(writer, 1);
    ta_write_byte(writer, TA_OP_F64_ADD);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->index);
    /* Deleted or non-enumerable when its turn comes: skip it. */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->object);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->key);
    ta_call_intrinsic(body, TA_INTRINSIC_OWN_ENUMERABLE);
    ta_write_byte(writer, TA_OP_I32_EQZ);
    ta_index_instruction(writer, TA_OP_BR_IF, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->receiver);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->cursor);
    ta_open_label(body, TA_OP_LOOP); /* shadow */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->cursor);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->object);
    ta_write_byte(writer, TA_OP_I64_EQ);
    ta_index_instruction(writer, TA_OP_BR_IF, 2); /* shadow, scan, found */
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->cursor);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->key);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_HAS_OWN);
    ta_index_instruction(writer, TA_OP_BR_IF, 1);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots->cursor);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_PROTOTYPE);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots->cursor);
    ta_index_instruction(writer, TA_OP_BR, 0);
    ta_close_label(body);
    ta_close_label(body); /* scan */
    ta_close_label(body); /* found */
}

/* for (x in e): the string keys of e's own and inherited enumerable
 * properties, integer keys ascending, then strings in insertion order, then
 * up the prototype chain; e null or undefined runs no iteration. Each
 * object's names are a snapshot taken when the loop reaches it. */
static bool ta_for_in(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    bool shared = ta_take(reader, "var");
    bool lexical = !shared && (ta_is(ta_peek(reader), "let") || ta_is(ta_peek(reader), "const"));
    bool writable = shared || !lexical || ta_is(ta_peek(reader), "let");
    if (lexical) ++reader->position;
    ta_bytes name = {0};
    ta_binding location = {0}, *target = NULL;
    ta_head_assignment assignment = {0}; /* end is nonzero for a head that is not a declaration. */
    uint32_t pattern = 0; /* One past a declaration pattern's opening token. */
    ta_head_names names = {0};
    if (!shared && !lexical) {
        assignment = (ta_head_assignment){reader->position, ta_head_keyword(reader, "in"), 0};
        if (assignment.end == UINT32_MAX) return ta_error(reader, "expected in");
        reader->position = assignment.end;
    } else if (ta_pattern_head(ta_peek(reader))) {
        pattern = reader->position + 1;
        reader->position = ta_pattern_close(reader->source, reader->position) + 1;
        names = (ta_head_names){pattern - 1, reader->position};
    } else {
        names = (ta_head_names){reader->position, reader->position + 1};
        if (!ta_identifier(reader, &name)) return false;
        if (ta_equal(name, ta_text("eval")) || ta_equal(name, ta_text("arguments")))
            return ta_early_error(reader, "eval and arguments cannot be bound in strict code");
        location.name = name;
        if (shared) target = ta_var_target(reader, body, &location);
        if ((shared && (!target || !target->writable || target->type != TA_DYNAMIC)) ||
            (lexical && ta_equal(name, ta_text("console"))))
            return ta_error(reader, "unsupported for-in binding");
    }
    if (!ta_expect(reader, "in")) return false;
    if (!shared && !assignment.end && !ta_head_shadowing(reader, body, names)) return false;
    uint32_t scope_base = body->binding_count;
    if (pattern || assignment.end) lexical = false;
    if (lexical) body->initializing = name;
    uint8_t type = ta_compile_expression(reader, body);
    body->initializing = (ta_bytes){0};
    if (!type || !ta_expect(reader, ")")) return false;
    ta_box_value(body, type);
    ta_function *fn = body->function;
    uint32_t first = fn->parameter_count + fn->local_count;
    if (first > TA_MAX_LOCALS - 7) return ta_error(reader, "for-in exceeds local limit");
    ta_for_in_slots slots = {first, first + 1, first + 2, first + 3, first + 4, first + 5};
    static const uint8_t types[] = {TA_DYNAMIC, TA_DYNAMIC, TA_ARRAY, TA_NUMBER, TA_DYNAMIC, TA_DYNAMIC};
    for (unsigned i = 0; i < sizeof types; ++i) fn->local_types[fn->local_count++] = types[i];
    ta_writer *writer = &body->writer;
    ta_index_instruction(writer, TA_OP_LOCAL_TEE, slots.receiver);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(writer, TA_OP_I64_EQ);
    ta_null_test(body, slots.receiver);
    ta_write_byte(writer, TA_OP_I32_OR);
    ta_open_label(body, TA_OP_IF);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(TA_NULL));
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots.object);
    ta_write_byte(writer, TA_OP_ELSE);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots.receiver);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots.object);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, slots.receiver);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_NAMES);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots.names);
    ta_close_label(body);
    ta_number_constant(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, slots.index);
    ta_open_label(body, TA_OP_BLOCK); /* stop */
    ta_open_label(body, TA_OP_LOOP); /* next */
    ta_for_in_next_key(body, &slots);
    if (assignment.end) {
        assignment.source = slots.key;
        if (!ta_head_target(reader, body, assignment)) return false;
    } else if (pattern) {
        /* Each iteration binds the pattern's names afresh from the key. */
        uint32_t after = reader->position;
        reader->position = pattern - 1;
        uint8_t kind = shared ? TA_PATTERN_VAR : writable ? TA_PATTERN_LET : TA_PATTERN_CONST;
        if (!ta_bind_pattern(reader, body, (ta_pattern_bind){slots.key, kind, shared ? 0 : scope_base})) return false;
        reader->position = after;
    } else if (lexical) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many loop bindings");
        ta_binding *b = &body->bindings[body->binding_count++];
        *b = (ta_binding){.name = name, .slot = slots.key, .type = TA_DYNAMIC, .writable = writable};
        if (ta_captured(body, name)) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, slots.key);
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
            if (!ta_store_cell_local(reader, body, b)) return false;
        }
    } else {
        if (target->cell) ta_index_instruction(writer, TA_OP_LOCAL_GET, target->slot);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, slots.key);
        ta_set_binding(body, target);
    }
    scope->body_bindings = body->binding_count;
    ta_open_label(body, TA_OP_BLOCK); /* continue */
    return true;
}

/* A for-in head: a single binding or name, then in, and no semicolon
 * before the closing parenthesis (for (a in b;;) is a classic for). */
static bool ta_for_in_head(const ta_reader *reader)
{
    const ta_token *tokens = reader->source->tokens;
    uint32_t i = reader->position, count = reader->source->count;
    bool declaration = i < count && (ta_is(tokens[i], "var") || ta_is(tokens[i], "let") || ta_is(tokens[i], "const"));
    if (declaration) ++i;
    if (declaration && i < count && ta_pattern_head(tokens[i])) {
        i = ta_pattern_close(reader->source, i) + 1;
        if (i >= count || !ta_is(tokens[i], "in")) return false;
    } else if (declaration || ta_head_keyword(reader, "in") == UINT32_MAX) {
        if (i + 1 >= count || tokens[i].kind != TA_WORD || !ta_is(tokens[i + 1], "in")) return false;
    }
    for (uint32_t depth = 0; i < count; ++i) {
        if (ta_is(tokens[i], "(") || ta_is(tokens[i], "[") || ta_is(tokens[i], "{")) ++depth;
        else if (ta_is(tokens[i], ")") || ta_is(tokens[i], "]") || ta_is(tokens[i], "}")) {
            if (!depth) return true;
            --depth;
        } else if (!depth && ta_is(tokens[i], ";")) return false;
    }
    return false;
}

static bool ta_for_start(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    scope->awaits = ta_take(reader, "await");
    if (scope->awaits && !ta_awaits(body)) return ta_early_error(reader, "for await needs an async function");
    if (!ta_expect(reader, "(")) return false;
    if (scope->awaits) return ta_for_of(reader, body, scope);
    if (ta_for_in_head(reader)) return ta_for_in(reader, body, scope);
    ta_token start = ta_peek(reader);
    if (!ta_is(start, "var") && !ta_is(start, "let") && !ta_is(start, "const") && ta_head_keyword(reader, "of") != UINT32_MAX)
        return ta_for_of(reader, body, scope);
    if ((ta_is(ta_peek(reader), "let") || ta_is(ta_peek(reader), "const") || ta_is(ta_peek(reader), "var")) && reader->position + 2 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 2], "of")) return ta_for_of(reader, body, scope);
    if ((ta_is(ta_peek(reader), "let") || ta_is(ta_peek(reader), "const") || ta_is(ta_peek(reader), "var")) &&
        reader->position + 1 < reader->source->count && ta_pattern_head(reader->source->tokens[reader->position + 1])) {
        uint32_t close = ta_pattern_close(reader->source, reader->position + 1);
        if (close + 1 < reader->source->count && ta_is(reader->source->tokens[close + 1], "of")) return ta_for_of(reader, body, scope);
    }
    ta_token head = ta_peek(reader);
    if ((ta_is(head, "let") || ta_is(head, "const")) && head.statement_end) {
        ta_tokens header = *reader->source;
        header.count = ta_token_at_byte(reader, head.statement_end);
        ta_reader declarations = *reader;
        declarations.source = &header;
        if (!ta_scope_cells(&declarations, body)) return false;
    }
    /* The initializer is parsed without the in operator: for (a in b;;)
     * is a syntax error, not a membership test. */
    for (uint32_t i = reader->position, depth = 0; i < reader->source->count; ++i) {
        ta_token token = reader->source->tokens[i];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        } else if (!depth && ta_is(token, ";")) break;
        else if (!depth && ta_is(token, "in")) {
            ta_reader at = *reader;
            at.position = i;
            bool classic = false;
            for (uint32_t j = i + 1, inner = 0; j < reader->source->count && !classic; ++j) {
                ta_token next = reader->source->tokens[j];
                if (ta_is(next, "(") || ta_is(next, "[") || ta_is(next, "{")) ++inner;
                else if (ta_is(next, ")") || ta_is(next, "]") || ta_is(next, "}")) {
                    if (!inner) break;
                    --inner;
                } else classic = !inner && ta_is(next, ";");
            }
            return ta_error(&at, classic ? "in is not allowed in a for initializer" : "unsupported for-in head");
        }
    }
    if (!ta_take(reader, ";")) {
        if (!ta_simple_statement(reader, body) ||
            !ta_is(reader->source->tokens[reader->position - 1], ";"))
            return ta_error(reader, "for initializer needs a semicolon");
    }
    scope->body_bindings = body->binding_count;
    ta_next_iteration(body, scope);
    ta_open_label(body, TA_OP_BLOCK);
    ta_open_label(body, TA_OP_LOOP);
    if (!ta_take(reader, ";")) {
        if (!ta_truth(reader, body, ta_compile_sequence(reader, body)) || !ta_expect(reader, ";")) return false;
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
    }
    scope->update_start = reader->position;
    uint32_t depth = 1;
    while (reader->position < reader->source->count) {
        if (ta_take(reader, "(")) ++depth;
        else if (ta_take(reader, ")")) {
            if (--depth == 0) break;
        } else ++reader->position;
    }
    if (depth != 0) return ta_error(reader, "unclosed for update");
    scope->update_end = reader->position - 1;
    ta_open_label(body, TA_OP_BLOCK);
    return true;
}

static void ta_open_try(ta_body *body)
{
    /* Normal execution skips the handler; a caught value exits the inner
     * i64 block. A second such region surrounds a catch that has a finally. */
    ta_open_label(body, TA_OP_BLOCK);
    ta_write_byte(&body->writer, TA_OP_BLOCK);
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    ta_open_label(body, TA_OP_TRY_TABLE);
    ta_write_byte(&body->writer, 1);
    ta_write_byte(&body->writer, 0); /* catch */
    ta_write_byte(&body->writer, 0); /* tinyscript.exception */
    ta_write_byte(&body->writer, 0); /* innermost surrounding label */
}

static void ta_enter_handler(ta_body *body)
{
    ta_close_label(body);
    ta_index_instruction(&body->writer, TA_OP_BR, 1);
    ta_close_label(body);
}

typedef struct {
    int32_t keys[TA_MAX_LOCALS], low, high;
    bool possible;
} ta_switch_keys;

static bool ta_switch_key(ta_reader selector, uint32_t colon, int32_t *key)
{
    ++selector.position;
    bool negative = ta_take(&selector, "-");
    ta_token number = ta_peek(&selector);
    double value;
    if (number.kind != TA_LITERAL_NUMBER || ta_bigint_token(number) ||
        selector.position + 1 >= selector.source->count || selector.source->tokens[selector.position + 1].offset != colon ||
        !ta_parse_number(number.text, TA_NUMBER_SOURCE, &value)) return false;
    if (negative) value = -value;
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return false;
    *key = (int32_t)value;
    return true;
}

/* Non-Number words are NaNs in the f64 lane. The key must be an exact
 * integer in range; every other input selects the default label. */
static bool ta_switch_table(ta_body *body, const ta_switch_keys *keys,
                            uint32_t slot, bool number, uint32_t cases, uint32_t fallback)
{
    uint32_t miss = fallback == UINT32_MAX ? cases : fallback;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    if (!number) ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
    ta_integer(&body->writer, (uint32_t)keys->low);
    ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_CASE_INDEX);
    uint32_t count = (uint32_t)keys->high - (uint32_t)keys->low + 1;
    uint32_t labels[2 * TA_MAX_LOCALS];
    for (uint32_t i = 0; i < count; ++i) labels[i] = miss;
    /* Earlier duplicate case labels win. */
    for (uint32_t i = cases; i; --i) {
        if (i - 1 != fallback) labels[(uint32_t)keys->keys[i - 1] - (uint32_t)keys->low] = i - 1;
    }
    ta_index_instruction(&body->writer, TA_OP_BR_TABLE, count);
    for (uint32_t i = 0; i < count; ++i) ta_write_unsigned(&body->writer, labels[i]);
    ta_write_unsigned(&body->writer, miss);
    return true;
}

/* Case selectors run once in source order until the first strict match.
 * The label for each clause ends immediately before its statements. Normal
 * execution then falls through the following clauses without retesting. */
static bool ta_switch_start(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    if (!ta_expect(reader, "(")) return false;
    ta_buffer *code = body->writer.output;
    size_t start = code->length;
    uint8_t discriminant = ta_compile_sequence(reader, body);
    if (!discriminant || !ta_expect(reader, ")") || !ta_expect(reader, "{")) return false;
    bool number = discriminant == TA_NUMBER;
    ta_reader at = *reader;
    uint32_t cases = 0, fallback = UINT32_MAX;
    ta_switch_keys keys = {.low = INT32_MAX, .high = INT32_MIN, .possible = number || discriminant == TA_DYNAMIC};
    while (ta_peek(&at).case_colon) {
        ta_token clause = ta_peek(&at);
        if (cases == TA_MAX_LOCALS) return ta_error(&at, "too many switch clauses");
        if (ta_is(clause, "default")) {
            if (fallback != UINT32_MAX) return ta_early_error(&at, "duplicate default clause");
            fallback = cases;
        } else if (keys.possible) {
            keys.possible = ta_switch_key(at, clause.case_colon, &keys.keys[cases]);
            if (keys.possible) {
                if (keys.keys[cases] < keys.low) keys.low = keys.keys[cases];
                if (keys.keys[cases] > keys.high) keys.high = keys.keys[cases];
            }
        }
        ++cases;
        at.position = ta_token_at_byte(&at, clause.statement_end);
    }
    if (!ta_is(ta_peek(&at), "}")) return ta_error(&at, "invalid switch clause");
    bool dense = keys.possible && cases - (fallback != UINT32_MAX) >= 3 &&
        (int64_t)keys.high - keys.low < 2 * cases;
    uint32_t slot;
    /* Constant selectors cannot change the discriminant. Read an existing
     * local at dispatch instead of allocating a copy in every call frame. */
    if (dense && code->length - start == 2 && code->data[start] == TA_OP_LOCAL_GET &&
        code->data[start + 1] < 0x80) { /* local.get with a one-byte LEB128 index */
        slot = code->data[start + 1];
        code->length = start;
    } else {
        ta_function *fn = body->function;
        slot = fn->parameter_count + fn->local_count;
        if (slot >= TA_MAX_LOCALS) return ta_error(reader, "switch exceeds local workspace");
        fn->local_types[fn->local_count++] = number ? TA_NUMBER : TA_DYNAMIC;
        if (!number) ta_box_value(body, discriminant);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    }
    if (!ta_scope_bindings(reader, body, true)) return false;
    scope->kind = TA_SCOPE_SWITCH;
    ta_open_label(body, TA_OP_BLOCK);
    scope->loop = (ta_loop){.parent = body->loop, .stop = body->labels, .next = body->loop ? body->loop->next : 0};
    for (uint32_t i = 0; i < cases; ++i) ta_open_label(body, TA_OP_BLOCK);
    scope->first_returns = fallback != UINT32_MAX;
    if (dense)
        return ta_switch_table(body, &keys, slot, number, cases, fallback);
    at = *reader;
    for (uint32_t i = 0; i < cases; ++i) {
        ta_token clause = ta_peek(&at);
        if (i != fallback) {
            uint32_t colon = ta_token_at_byte(&at, clause.case_colon);
            ta_tokens span = *at.source;
            span.count = colon;
            ta_reader selector = at;
            selector.source = &span;
            ++selector.position;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
            if (number) ta_box_value(body, TA_NUMBER);
            uint8_t type = ta_compile_sequence(&selector, body);
            if (!type || selector.position != colon) return ta_error(&selector, "unsupported case selector");
            ta_box_value(body, type);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_EQUAL);
            ta_index_instruction(&body->writer, TA_OP_BR_IF, i);
        }
        at.position = ta_token_at_byte(&at, clause.statement_end);
    }
    ta_index_instruction(&body->writer, TA_OP_BR, fallback == UINT32_MAX ? cases : fallback);
    return true;
}

static bool ta_block_start(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    scope->binding_count = body->binding_count;
    if (ta_take(reader, "switch")) return ta_switch_start(reader, body, scope);
    if (ta_is(ta_peek(reader), "try")) {
        scope->try_clauses = ta_peek(reader).try_clauses;
        ++reader->position;
        if (!ta_expect(reader, "{")) return false;
        body->program->exception_tag = true;
        scope->kind = TA_SCOPE_NATIVE_TRY;
        if (!scope->try_clauses) return ta_early_error(reader, "try requires catch or finally");
        if (scope->try_clauses & TA_HAS_FINALLY) {
            ta_function *fn = body->function;
            uint32_t slot = fn->parameter_count + fn->local_count;
            if (slot > TA_MAX_LOCALS - 2) return ta_error(reader, "finally exceeds local limit");
            fn->local_types[fn->local_count++] = TA_DYNAMIC;
            fn->local_types[fn->local_count++] = TA_BOOLEAN;
            scope->cleanup = (ta_cleanup){.parent = body->cleanup, .label = body->labels + 1,
                                         .value = slot, .kind = slot + 1};
            ta_integer(&body->writer, TA_TINYSCRIPT_NEXT);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, scope->cleanup.kind);
            ta_open_try(body);
        }
        if (scope->try_clauses & TA_HAS_CATCH) {
            ++body->catches;
            ta_open_try(body);
        }
        return true;
    } else if (ta_take(reader, "{")) {
        scope->kind = TA_SCOPE_BLOCK;
        ta_open_label(body, TA_OP_BLOCK);
    } else if (ta_take(reader, "if")) {
        if (!ta_condition(reader, body)) return false;
        scope->kind = TA_SCOPE_IF;
        scope->single = !ta_take(reader, "{");
        ta_open_label(body, TA_OP_IF);
    } else if (ta_take(reader, "while")) {
        scope->kind = TA_SCOPE_WHILE;
        ta_open_label(body, TA_OP_BLOCK);
        ta_open_label(body, TA_OP_LOOP);
        if (!ta_condition(reader, body)) return false;
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
        scope->single = !ta_take(reader, "{");
    } else if (ta_take(reader, "do")) {
        scope->kind = TA_SCOPE_DO;
        ta_open_label(body, TA_OP_BLOCK);
        ta_open_label(body, TA_OP_LOOP);
        ta_open_label(body, TA_OP_BLOCK);
        scope->single = !ta_take(reader, "{");
    } else if (ta_take(reader, "for")) {
        scope->kind = TA_SCOPE_FOR;
        if (!ta_for_start(reader, body, scope)) return false;
        scope->single = !ta_take(reader, "{");
    }
    return true;
}

static bool ta_for_update(ta_reader *reader, ta_body *body, const ta_scope *scope)
{
    if (scope->update_start == scope->update_end) return true;
    ta_tokens tokens = *reader->source;
    tokens.count = scope->update_end;
    ta_reader update = *reader;
    update.source = &tokens;
    update.position = scope->update_start;
    if (ta_is(ta_peek(&update), "let") || ta_is(ta_peek(&update), "const") ||
        ta_is(ta_peek(&update), "return") || ta_is(ta_peek(&update), ";"))
        return ta_error(&update, "for update requires an expression or assignment");
    while (update.position < scope->update_end) {
        uint32_t end = update.position;
        while (end < scope->update_end && !tokens.tokens[end].for_separator) ++end;
        tokens.count = end;
        if (!ta_simple_statement(&update, body) || update.position != end)
            return ta_error(&update, "unparsed for update");
        if (end == scope->update_end) break;
        ++update.position;
    }
    return true;
}

static bool ta_catch_parameter(ta_reader *reader, ta_body *body, uint8_t type)
{
    bool parenthesized = ta_take(reader, "(");
    if (parenthesized && ta_pattern_head(ta_peek(reader))) {
        /* catch ({message}): the thrown value binds through the pattern, in the catch's scope. */
        uint32_t close = ta_pattern_close(reader->source, reader->position);
        uint32_t source = ta_temporary_local(body, TA_DYNAMIC);
        if (type != TA_DYNAMIC) return ta_error(reader, "a numeric catch binding cannot be a pattern");
        if (source == UINT32_MAX) return ta_error(reader, "catch binding exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, source);
        if (!ta_bind_pattern(reader, body, (ta_pattern_bind){source, TA_PATTERN_LET, body->binding_count})) return false;
        reader->position = close + 1;
        return ta_expect(reader, ")");
    }
    if (parenthesized) {
        ta_bytes name;
        if (!ta_identifier(reader, &name) || !ta_expect(reader, ")")) return false;
        if (ta_equal(name, ta_text("console"))) return ta_error(reader, "catch binding shadows host capability");
        if (ta_equal(name, ta_text("eval")) || ta_equal(name, ta_text("arguments")))
            return ta_early_error(reader, "eval and arguments cannot be bound in strict code");
        /* The catch block may not declare its parameter's name lexically. */
        for (uint32_t i = reader->position + 1, depth = 0; i < reader->source->count; ++i) {
            ta_token token = reader->source->tokens[i];
            const ta_lexical *nested = token.closure ? body->program->closures[token.closure - 1] : NULL;
            if (!depth && ((token.lexical && ta_equal(token.text, name)) ||
                           (nested && nested->declaration && ta_equal(nested->source.name, name)))) {
                ta_reader at = *reader;
                at.position = i;
                return ta_error(&at, "catch block redeclares its parameter");
            }
            if (nested) { i = nested->after - 1; continue; }
            if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
            else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
                if (!depth) break;
                --depth;
            }
        }
        ta_function *function = body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot >= TA_MAX_LOCALS || body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "catch binding exceeds local limit");
        function->local_types[function->local_count++] = type;
        body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = slot, .type = type, .writable = true};
        if (ta_captured(body, name)) {
            ta_box_value(body, type);
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
            if (!ta_store_cell_local(reader, body, &body->bindings[body->binding_count - 1])) return false;
        } else ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    } else ta_write_byte(&body->writer, TA_OP_DROP);
    return true;
}

/* The end of a native cleanup region (a finally, or a for-of's
 * IteratorClose): the completion that entered it goes on, a throw rethrown,
 * a return returned, a loop exit forwarded. */
static bool ta_finish_native_cleanup(ta_reader *reader, ta_body *body, const ta_cleanup *cleanup)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
    ta_integer(&body->writer, TA_TINYSCRIPT_THROW);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->value);
    ta_index_instruction(&body->writer, TA_OP_THROW, 0);
    ta_close_label(body);
    if (cleanup->returns) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
        ta_integer(&body->writer, TA_TINYSCRIPT_RETURN);
        ta_write_byte(&body->writer, TA_OP_I32_EQ);
        ta_open_label(body, TA_OP_IF);
        if (cleanup->return_slot) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->return_slot - 1);
        if (!ta_ordinary_return(reader, body, body->function->result_type)) return false;
        ta_close_label(body);
    }
    if (cleanup->breaks) ta_forward_loop_exit(body, cleanup, true);
    if (cleanup->continues) ta_forward_loop_exit(body, cleanup, false);
    return true;
}

/* Whether the body of a for-of that follows the protocol is running, so
 * that leaving it closes the iterator: its cursor is -2. One register block. */
static void ta_protocol_inside(ta_body *body, const ta_scope *scope)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, scope->cursor);
    ta_integer(&body->writer, UINT32_MAX - 1); /* -2 */
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
}

/* The end of a for-of that may follow the protocol (ECMA-262 14.7.5.7):
 * IteratorClose when break, return, throw or an outer loop's exit leaves
 * the body (7.4.11). The loop's end and its break leave the try region,
 * close after a break, and branch past the cleanup block; return, throw
 * and outer exits reach its end, close (a throw discards the errors of
 * closing) and go on. A done iterator branched past all of this. */
static bool ta_close_protocol(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    ta_writer *w = &body->writer;
    if (scope->guards) ta_close_label(body); /* try_table */
    ta_protocol_inside(body, scope);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_close_iterator(reader, body, scope->record)) return false;
    ta_write_byte(w, TA_OP_END);
    if (scope->guards) {
        ta_index_instruction(w, TA_OP_BR, 3); /* i64 block, block, cleanup, after */
        ta_close_label(body); /* i64 block: a thrown value */
        ta_index_instruction(w, TA_OP_LOCAL_SET, scope->cleanup.value);
        ta_integer(w, TA_TINYSCRIPT_THROW);
        ta_index_instruction(w, TA_OP_LOCAL_SET, scope->cleanup.kind);
        ta_close_label(body); /* block */
        ta_close_label(body); /* cleanup: return and outer exits arrive here */
        body->cleanup = scope->cleanup.parent;
        ta_protocol_inside(body, scope);
        ta_open_label(body, TA_OP_IF);
        ta_index_instruction(w, TA_OP_LOCAL_GET, scope->cleanup.kind);
        ta_integer(w, TA_TINYSCRIPT_THROW);
        ta_write_byte(w, TA_OP_I32_EQ);
        ta_open_label(body, TA_OP_IF);
        ta_open_try(body);
        if (!ta_close_iterator(reader, body, scope->record)) return false;
        ta_enter_handler(body);
        ta_write_byte(w, TA_OP_DROP);
        ta_close_label(body);
        ta_write_byte(w, TA_OP_ELSE);
        if (!ta_close_iterator(reader, body, scope->record)) return false;
        ta_close_label(body);
        ta_close_label(body);
        if (!ta_finish_native_cleanup(reader, body, &scope->cleanup)) return false;
    }
    ta_close_label(body); /* after */
    scope->closes = false;
    return true;
}

static bool ta_block_end(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    body->binding_count = scope->binding_count;
    if (scope->kind == TA_SCOPE_NATIVE_TRY && (scope->try_clauses & TA_HAS_CATCH)) {
        --body->catches;
        ta_enter_handler(body);
        if (!ta_expect(reader, "catch") || !ta_catch_parameter(reader, body, TA_DYNAMIC) ||
            !ta_expect(reader, "{")) return false;
        scope->kind = TA_SCOPE_NATIVE_CATCH;
        scope->first_returns = scope->returns;
        scope->returns = false;
        return ta_scope_cells(reader, body);
    }
    if (scope->kind == TA_SCOPE_NATIVE_TRY || scope->kind == TA_SCOPE_NATIVE_CATCH) {
        if (scope->kind == TA_SCOPE_NATIVE_CATCH) {
            ta_close_label(body);
            scope->returns = scope->returns && scope->first_returns;
        }
        if (!(scope->try_clauses & TA_HAS_FINALLY)) {
            scope->kind = TA_SCOPE_FUNCTION;
            return true;
        }
        ta_enter_handler(body);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, scope->cleanup.value);
        ta_integer(&body->writer, TA_TINYSCRIPT_THROW);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, scope->cleanup.kind);
        ta_close_label(body);
        body->cleanup = scope->cleanup.parent;
        scope->kind = TA_SCOPE_NATIVE_FINALLY;
        scope->first_returns = scope->returns;
        scope->returns = false;
        return ta_expect(reader, "finally") && ta_expect(reader, "{") && ta_scope_cells(reader, body);
    }
    if (scope->kind == TA_SCOPE_NATIVE_FINALLY) {
        if (!ta_finish_native_cleanup(reader, body, &scope->cleanup)) return false;
        scope->returns = scope->returns || scope->first_returns;
        scope->kind = TA_SCOPE_FUNCTION;
        return true;
    }
    if (scope->kind == TA_SCOPE_SWITCH) {
        ta_close_label(body);
        body->loop = scope->loop.parent;
        scope->returns = scope->first_returns && scope->returns && !scope->loop.breaks;
        scope->kind = TA_SCOPE_FUNCTION;
        return true;
    }
    if (scope->kind == TA_SCOPE_IF && ta_take(reader, "else")) {
        scope->single = !ta_take(reader, "{");
        ta_write_byte(&body->writer, TA_OP_ELSE);
        scope->kind = TA_SCOPE_ELSE;
        scope->first_returns = scope->returns;
        scope->returns = false;
        return scope->single || ta_scope_cells(reader, body);
    }
    if (scope->kind == TA_SCOPE_FOR) {
        ta_close_label(body);
        body->binding_count = scope->body_bindings;
        if (scope->update_start) ta_next_iteration(body, scope);
        if (!ta_for_update(reader, body, scope)) return false;
        body->binding_count = scope->binding_count;
    }
    if (scope->kind == TA_SCOPE_WHILE || scope->kind == TA_SCOPE_DO || scope->kind == TA_SCOPE_FOR) {
        if (scope->kind == TA_SCOPE_DO) {
            ta_close_label(body); /* continue reaches the condition */
            if (!ta_expect(reader, "while") || !ta_condition(reader, body)) return false;
            ta_take(reader, ";");
            ta_index_instruction(&body->writer, TA_OP_BR_IF, 0);
        } else ta_index_instruction(&body->writer, TA_OP_BR, 0);
        ta_close_label(body);
        body->loop = scope->loop.parent;
    }
    if (scope->kind == TA_SCOPE_BLOCK && scope->loop.label_only) body->loop = scope->loop.parent;
    ta_close_label(body);
    if (scope->closes && !ta_close_protocol(reader, body, scope)) return false;
    scope->returns = scope->returns && (scope->kind == TA_SCOPE_BLOCK ||
                                       (scope->kind == TA_SCOPE_ELSE && scope->first_returns));
    scope->kind = TA_SCOPE_FUNCTION;
    return true;
}

typedef struct { ta_scope *scopes; uint32_t end; } ta_statement_span;

/* Whether a target's label set names the identifier at token. */
static bool ta_names_label(const ta_reader *reader, const ta_loop *loop, ta_token name)
{
    for (uint32_t i = 0; i < loop->label_count; ++i)
        if (ta_equal(reader->source->tokens[loop->label_first + 2 * i].text, name.text)) return true;
    return false;
}

/* break or continue, with the reader after the keyword (14.8, 14.9). A label names the
 * enclosing statement it reaches; continue reaches only a loop. A labelled branch that leaves a
 * finally or a for-of that closes its iterator on its way is refused: their cleanup forwards a
 * branch to the innermost loop only. */
static bool ta_branch(ta_reader *reader, ta_body *body, bool stop)
{
    ta_loop *target = NULL;
    ta_token name = ta_peek(reader);
    if (!ta_line_break(reader) && name.identifier && !ta_is(name, ";") && !ta_is(name, "}")) {
        ++reader->position;
        bool crosses = false;
        for (ta_loop *loop = body->loop; loop && !target; loop = loop->parent) {
            if (ta_names_label(reader, loop, name)) target = loop;
            else crosses = crosses || loop->closes;
        }
        if (!target) return ta_early_error(reader, "the label is not an enclosing statement's");
        if (!stop && !target->iterates) return ta_early_error(reader, "continue names a label that is not a loop's");
        if (target != ta_unlabelled_target(body, stop) &&
            (crosses || (body->cleanup && body->cleanup->label > (stop ? target->stop : target->next))))
            return ta_error(reader, "a labelled branch out of a finally or an iterator loop");
    } else {
        target = ta_unlabelled_target(body, stop);
        if (!target) return ta_early_error(reader, "branch has no enclosing target");
    }
    ta_exit_loop(body, target, stop);
    return ta_end_statement(reader);
}

/* The labels before a statement (14.13): identifier-colon pairs; a label an enclosing statement
 * has already, or the same twice, is an early error. */
static bool ta_statement_labels(ta_reader *reader, ta_body *body, ta_loop *labels)
{
    const ta_tokens *source = reader->source;
    labels->label_first = reader->position;
    labels->label_count = 0;
    while (reader->position + 1 < source->count && ta_peek(reader).identifier && !ta_peek(reader).case_colon &&
           ta_is(source->tokens[reader->position + 1], ":")) {
        ta_token name = ta_peek(reader);
        ta_reader word = *reader;
        ta_bytes ignored;
        /* A label is a LabelIdentifier: yield is reserved in strict code, await in a module and an async body. */
        if (ta_is(name, "await") ? !ta_script_source(body->program, reader->source_index) || ta_awaits(body)
                                 : !ta_identifier(&word, &ignored)) return ta_early_error(reader, "a reserved word cannot be a label");
        if (ta_names_label(reader, labels, name)) return ta_early_error(reader, "duplicate label");
        for (const ta_loop *loop = body->loop; loop; loop = loop->parent)
            if (ta_names_label(reader, loop, name)) return ta_early_error(reader, "duplicate label");
        ++labels->label_count;
        reader->position += 2;
    }
    return true;
}

/* Compile statements until the span's end, each nested statement a scope
 * of its own; the outermost scope is the function's or the step's. */
static bool ta_statements(ta_reader *reader, ta_body *body, ta_statement_span span)
{
    ta_scope *scopes = span.scopes;
    uint32_t depth = 1;
    bool complete = false;
    while (reader->position < span.end || (scopes[depth - 1].single && complete)) {
        if (scopes[depth - 1].single ? complete : ta_take(reader, "}")) {
            if (depth < 2 || !ta_block_end(reader, body, &scopes[depth - 1])) return false;
            complete = scopes[depth - 1].kind == TA_SCOPE_FUNCTION;
            if (complete) {
                ta_release_temporaries(body, scopes[depth - 1].live_temporaries);
                bool returns = scopes[--depth].returns;
                scopes[depth - 1].returns = scopes[depth - 1].returns || returns;
            }
            continue;
        }
        if (scopes[depth - 1].kind == TA_SCOPE_SWITCH && ta_peek(reader).case_colon) {
            reader->position = ta_token_at_byte(reader, ta_peek(reader).case_colon) + 1;
            ta_close_label(body);
            scopes[depth - 1].returns = false;
            continue;
        }
        complete = true;
        if (scopes[depth - 1].single && (ta_is(ta_peek(reader), "const") || ta_is(ta_peek(reader), "let") ||
                                         ta_peek(reader).form == TA_FORM_DECLARATION || ta_peek(reader).class_declaration ||
                                         ta_using_declaration(reader)))
            return ta_early_error(reader, "lexical declarations require a block here");
        if (ta_is(ta_peek(reader), "break") || ta_is(ta_peek(reader), "continue")) {
            bool stop = ta_is(ta_peek(reader), "break");
            ++reader->position;
            if (!ta_branch(reader, body, stop)) return false;
            continue;
        }
        ta_loop labels = {0};
        if (!ta_statement_labels(reader, body, &labels)) return false;
        if (labels.label_count) {
            ta_token labelled = ta_peek(reader);
            if (!ta_is(labelled, "{") && !ta_is(labelled, "for") && !ta_is(labelled, "while") && !ta_is(labelled, "do"))
                return ta_error(reader, "a label on this kind of statement");
        }
        ta_scope scope = {.kind = TA_SCOPE_FUNCTION, .live_temporaries = body->live_temporary_count};
        if (!ta_block_start(reader, body, &scope)) return false;
        if (scope.kind != TA_SCOPE_FUNCTION && scope.kind != TA_SCOPE_SWITCH && !scope.single && !ta_scope_cells(reader, body)) return false;
        if (scope.kind == TA_SCOPE_FUNCTION) {
            bool returns = ta_is(ta_peek(reader), "return") || ta_is(ta_peek(reader), "throw");
            if (!ta_simple_statement(reader, body)) return false;
            ta_release_temporaries(body, scope.live_temporaries);
            scopes[depth - 1].returns = scopes[depth - 1].returns || returns;
        } else {
            if (depth == TA_MAX_LOCALS) return ta_error(reader, "too many nested blocks");
            complete = false;
            scopes[depth] = scope;
            if ((scope.kind == TA_SCOPE_NATIVE_TRY && (scope.try_clauses & TA_HAS_FINALLY)) ||
                (scope.closes && scope.guards))
                body->cleanup = &scopes[depth].cleanup;
            if (scope.kind == TA_SCOPE_SWITCH) body->loop = &scopes[depth].loop;
            if (scope.kind == TA_SCOPE_WHILE || scope.kind == TA_SCOPE_DO || scope.kind == TA_SCOPE_FOR) {
                uint32_t width = scope.kind == TA_SCOPE_WHILE ? 2u : 3u;
    scopes[depth].loop = (ta_loop){.parent = body->loop, .stop = body->labels - width + 1, .next = body->labels,
        .iterates = true, .closes = scope.closes, .label_first = labels.label_first, .label_count = labels.label_count};
    body->loop = &scopes[depth].loop;
} else if (labels.label_count) {
    /* A labelled block: break L leaves the block's own label; continue passes through to the loop. */
    scopes[depth].loop = (ta_loop){.parent = body->loop, .stop = body->labels, .next = body->loop ? body->loop->next : 0,
        .label_only = true, .label_first = labels.label_first, .label_count = labels.label_count};
    body->loop = &scopes[depth].loop;
}
            ++depth;
        }
    }
    if (depth != 1) return ta_error(reader, "unfinished block");
    return true;
}

/* A guest's call of a generator returns the generator object here (27.5.3.1); next resumes with its
 * handle. An async function's call returns the promise the driver steps its generator for
 * (27.7.5.1). The embedder's call of a generator's body itself drives it as a host generator: its
 * yields park the invocation, and the host resumes it with a number. */
static bool ta_generator_start(ta_reader *reader, ta_body *body)
{
    ta_function *function = body->function;
    uint32_t self = ta_frame_local(function, TA_BOOLEAN);
    if (self == UINT32_MAX || ta_frame_local(function, TA_DYNAMIC) != self + 1 || ta_frame_local(function, TA_BOOLEAN) != self + 2)
        return ta_error(reader, "generator frame exceeds local limit");
    body->generator = self + 1;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, function->parameter_count - 3);
    ta_call_intrinsic(body, ta_async_body(body) ? TA_INTRINSIC_ASYNC_START : TA_INTRINSIC_GENERATOR_START);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, self);
    return true;
}

/* The embedder's call of an exported async function is a guest call of its generic entry, whose
 * result is the promise; the call's jobs run when the invocation ends. */
static bool ta_async_export(ta_reader *reader, ta_body *body)
{
    const ta_function *function = body->function;
    uint32_t arity = body->program->arity;
    if (function->parameter_count > arity) return ta_error(reader, "argument count exceeds image frame width");
    if (!ta_address_definition(body->program, body->owner)) return ta_error(reader, "async function has no generic entry");
    ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + body->owner);
    ta_box_value(body, TA_FUNCTION);
    for (uint32_t i = 0; i < arity; ++i) {
        if (i < function->parameter_count) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, i);
        ta_box_value(body, i < function->parameter_count ? function->parameter_types[i] : TA_VOID);
    }
    ta_integer(&body->writer, function->parameter_count);
    ta_call_definition(body, TA_CALL_DISPATCH);
    ta_close_label(body);
    return !body->writer.failed;
}

static bool ta_compile_scopes(ta_reader *reader, ta_body *body, ta_scope *scopes)
{
    ta_function *function = body->function;
    const ta_function *source = body->generic_source ? body->generic_source : function;
    ta_lexical *lexical = body->lexical;
    bool derived = source->callable_kind == TA_JS_DERIVED;
    if (source->callable_kind >= TA_JS_CLASS) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->program->arity + 2);
        ta_box_value(body, TA_VOID);
        ta_write_byte(&body->writer, TA_OP_I64_EQ);
        ta_empty_block(&body->writer, TA_OP_IF);
        if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Class constructor requires new"))) return false;
        ta_write_byte(&body->writer, TA_OP_END);
    }
    if (lexical) {
        for (uint32_t i = 0; i < lexical->capture_count; ++i) {
            ta_capture capture = lexical->captures[i];
            ta_binding *b = &body->bindings[body->binding_count++];
            *b = (ta_binding){.name = capture.name, .shape = capture.shape, .host_layout = capture.host_layout, .writable = capture.writable};
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, function->parameter_count - 3);
            ta_integer(&body->writer, i);
            ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CELL);
            if (!ta_store_cell_local(reader, body, b)) return false;
        }
        if (lexical->home) {
            if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "method home exceeds binding limit");
            ta_binding *home = &body->bindings[body->binding_count++];
            *home = (ta_binding){.name = ta_text("super.home")};
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, function->parameter_count - 3);
            ta_integer(&body->writer, lexical->capture_count);
            ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CELL);
            if (!ta_store_cell_local(reader, body, home)) return false;
        }
        if (!lexical->declaration && source->name.length && !lexical->arrow) {
            if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
            body->bindings[body->binding_count++] = (ta_binding){.name = source->name, .slot = function->parameter_count - 3,
                .type = TA_DYNAMIC};
        }
    }
    if (lexical && lexical->implicit_derived) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->program->arity + 2);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->program->arity + 1);
        ta_call_intrinsic(body, TA_INTRINSIC_SUPER_CONSTRUCTOR);
        for (uint32_t i = 0; i < body->program->arity; ++i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, i + 1);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->program->arity + 3);
        ta_call_definition(body, UINT32_MAX);
        if (!ta_initialize_fields(reader, body, lexical->fields, true)) return false;
        ta_close_label(body);
        return !body->writer.failed;
    }
    if (lexical && source->callable_kind == TA_JS_CLASS && lexical->fields) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 0);
        if (!ta_initialize_fields(reader, body, lexical->fields, true)) return false;
        ta_write_byte(&body->writer, TA_OP_DROP);
    }
    uint32_t first = lexical ? lexical->capture_count : 0;
    if (function->script) {
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot >= TA_MAX_LOCALS) return ta_error(reader, "script this exceeds local workspace");
        function->local_types[function->local_count++] = TA_RECORD;
        ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
        body->bindings[body->binding_count++] = (ta_binding){.name = ta_text("this"), .slot = slot, .type = TA_RECORD};
    } else if ((!lexical || !lexical->arrow) && (body->generic_source || ta_captured(body, ta_text("this")))) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
        body->bindings[body->binding_count++] = (ta_binding){.name = ta_text("this"), .type = body->generic_source ? TA_DYNAMIC : TA_VOID};
    }
    if (derived) {
        ta_binding *self = ta_local(body, ta_text("this"));
        if (!self || body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "derived constructor frame exceeds workspace");
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, ta_tag_prefix(0));
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(reader, body, self)) return false;
        body->bindings[body->binding_count++] = (ta_binding){.name = ta_text("super.callee"),
            .type = TA_DYNAMIC, .slot = body->program->arity + 1};
    }
    if (!function->script && (!lexical || !lexical->arrow) && (derived || ta_uses_frame_binding(body->program, source, TA_FRAME_TARGET | TA_FRAME_SUPER_CALL))) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
        body->bindings[body->binding_count++] = (ta_binding){.name = ta_text("new.target"),
            .type = body->generic_source ? TA_DYNAMIC : TA_VOID, .slot = body->program->arity + 2};
    }
    uint32_t parameter_base = body->binding_count;
    for (uint32_t index = 0; index < source->parameter_count; ++index) {
        if (ta_equal(source->parameters[index], ta_text("console")))
            return ta_error(reader, "parameter shadows host capability");
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
        body->bindings[body->binding_count++] = (ta_binding){
            .name = source->parameters[index], .slot = index + (body->generic_source != NULL),
            .type = body->generic_source ? TA_DYNAMIC : function->parameter_types[index], .writable = true,
            .shape = source->parameter_shapes ? source->parameter_shapes[index] : NULL,
            .host_layout = !lexical && !body->library ?
                ta_host_layout(reader, source->name, source->parameters[index]) : NULL};
    }
    /* An async function's parameters are bound in its body: an abrupt initializer rejects (27.7.5.2). */
    if (ta_async_body(body) && body->generic_source && !ta_generator_start(reader, body)) return false;
    if (ta_async_body(body) && !body->generic_source) return ta_async_export(reader, body);
    if (!ta_parameter_prologue(reader, body, source)) return false;
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_binding *b = &body->bindings[i];
        if (b->cell || !ta_captured(body, b->name)) continue;
        if (b->type != TA_VOID) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
        ta_box_value(body, b->type);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(reader, body, b)) return false;
    }
    if (ta_generator_body(body) && body->generic_source && !ta_async_body(body) && !ta_generator_start(reader, body)) return false;
    if (ta_generator_body(body) && !body->generic_source && !function->exported) {
        /* Only the embedder calls a generator's body by its own name, and only an exported one;
         * the generic entry, which every guest call takes, is compiled and checked instead. */
        if (!ta_address_definition(body->program, body->owner)) return ta_error(reader, "generator has no generic entry");
        ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
        ta_close_label(body);
        return !body->writer.failed;
    }
    if (lexical && lexical->expression) {
        ta_tokens limited = *reader->source;
        limited.count = source->end;
        ta_reader at = *reader;
        at.source = &limited;
        uint8_t type = ta_compile_expression(&at, body);
        if (!type || at.position != limited.count) return ta_error(reader, "unsupported arrow expression");
        ta_box_value(body, type);
        if (body->generator) ta_generator_completion(body);
        ta_close_label(body);
        return !body->writer.failed;
    }
    if (function->script) {
        if (!ta_prepare_script(reader, body)) return false;
    } else if (!ta_hoist_vars(reader, body, parameter_base)) return false;
    if (!ta_scope_cells(reader, body)) return false;
    if (!function->declarations_only && !ta_statements(reader, body, (ta_statement_span){scopes, function->end}))
        return false;
    if (function->result_type != TA_VOID) {
        if (scopes[0].returns) ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
        else if (derived) ta_get_binding(body, ta_local(body, ta_text("this")));
        else if (body->generator) {
            ta_box_value(body, TA_VOID);
            ta_generator_completion(body);
        } else if (function->result_type == TA_DYNAMIC) ta_box_value(body, TA_VOID);
        else if (function->infer_result) {
            body->widen_result = true;
            return false;
        } else return ta_error(reader, "scalar function must return a value on all normal paths");
    }
    ta_close_label(body);
    return !body->writer.failed;
}

bool ta_compile_body(ta_reader *reader, ta_body *body)
{
    const ta_body entry = *body;
    const ta_reader first = *reader;
    ta_emission_mark mark = ta_mark_emission(body);
    uint8_t result_type = body->function->result_type;
    for (;;) {
        ta_scope scopes[TA_MAX_LOCALS] = {{.kind = TA_SCOPE_FUNCTION}};
        body->reader = reader;
        bool ok = ta_compile_scopes(reader, body, scopes);
        body->reader = entry.reader;
        body->cleanup = NULL;
        body->loop = NULL;
        if (ok || !body->widen_local) return ok;
        /* Discard the speculative body. The declaration keeps its new fact,
         * so each mutable binding can cause at most one retry. */
        ta_restore_emission(body, &mark);
        body->function->result_type = result_type;
        *reader = first;
        *body = entry;
    }
}

/* A statement at a module's top level compiles as in a function body, in
 * the start function's frame. Its var bindings are the module's; its
 * blocks' lexical bindings are the start function's locals. */
bool ta_module_statement(ta_reader *reader, ta_body *body)
{
    ta_function *function = body->function;
    uint32_t saved_body = function->body, saved_end = function->end;
    function->body = UINT32_MAX;
    function->end = reader->source->count;
    const ta_body entry = *body;
    const ta_reader first = *reader;
    ta_emission_mark mark = ta_mark_emission(body);
    bool ok;
    for (;;) {
        ta_scope scopes[TA_MAX_LOCALS] = {{.kind = TA_SCOPE_FUNCTION}};
        body->reader = reader;
        ok = ta_statements(reader, body, (ta_statement_span){scopes, reader->source->count});
        body->reader = entry.reader;
        body->cleanup = NULL;
        body->loop = NULL;
        if (ok || !body->widen_local) break;
        /* As in a function body: a widened declaration keeps its new fact. */
        ta_restore_emission(body, &mark);
        *reader = first;
        *body = entry;
    }
    function->body = saved_body;
    function->end = saved_end;
    return ok;
}
