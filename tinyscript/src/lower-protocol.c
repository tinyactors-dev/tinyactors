/* Generated protocol drivers: dispatch, search, descriptor, own-value, iterable, coercion and
 * visitor functions emitted as WASM. */
#include "compiler-internal.h"

typedef struct { uint32_t receiver, method, argument; uint8_t type; } ta_protocol_call;

static void ta_dispatch_one(ta_body *body, ta_protocol_call call)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_GET, call.receiver);
    ta_index_instruction(w, TA_OP_LOCAL_GET, call.method);
    ta_index_instruction(w, TA_OP_LOCAL_GET, call.argument);
    ta_box_value(body, call.type);
    for (unsigned i = 1; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(w, 1);
    ta_call_definition(body, TA_CALL_DISPATCH);
}

static void ta_search_method(ta_body *body, uint32_t pattern)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, pattern);
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, TA_WELL_KNOWN_SEARCH);
    ta_box_value(body, TA_SYMBOL);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
}

static void ta_value_is_native(ta_body *body, unsigned id)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 1);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NATIVE) | id);
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
}

static void ta_nullish_local(ta_body *body, uint32_t slot)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NULL));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_I32_OR);
}

/* This code executes inside the guest dispatcher. Ordinary GetMethod and a
 * user-defined @@search can suspend or throw through the same guest frames
 * as a normal method call. Native execution never calls back into the VM. */
static void ta_search_type(ta_body *body, uint32_t slot, unsigned type)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TYPEOF);
    ta_emit_type_name(&body->writer, type);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
}

static void ta_search_get(ta_body *body, unsigned receiver, uint32_t field)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_integer(&body->writer, field);
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
}

typedef struct { uint32_t key, previous; } ta_last_index;

/* Search restores lastIndex only if the property actually changed. The
 * shared SameValue implementation handles NaN, signed zero, and equal text
 * represented by different guest string handles. */
static void ta_restore_search_index(ta_body *body, ta_last_index index)
{
    ta_writer *w = &body->writer;
    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_SEARCH);
    ta_empty_block(w, TA_OP_IF);
    ta_box_value(body, TA_VOID);
    ta_integer(w, TA_NATIVE_STATIC_OBJECT_IS);
    ta_box_value(body, TA_NATIVE);
    ta_search_get(body, 0, index.key);
    ta_index_instruction(w, TA_OP_LOCAL_GET, index.previous);
    ta_call_intrinsic(body, TA_INTRINSIC_CALL_NATIVE_PAIR);
    ta_write_byte(w, TA_OP_I32_WRAP_I64);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_integer(w, index.key);
    ta_box_value(body, TA_STRING);
    ta_index_instruction(w, TA_OP_LOCAL_GET, index.previous);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_WRITE);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
}

static bool ta_emit_regexp_methods(ta_reader *reader, ta_body *body)
{
    ta_writer *w = &body->writer;
    uint32_t text = ta_frame_local(body->function, TA_STRING);
    uint32_t method = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t result = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t previous = ta_frame_local(body->function, TA_DYNAMIC);
    uint32_t descriptor = ta_frame_local(body->function, TA_BOOLEAN);
    uint32_t answer = ta_frame_local(body->function, TA_NUMBER);
    uint32_t index_key, exec_key, last_key;
    if (answer == UINT32_MAX ||
        !ta_intern_string(reader, body, (ta_token){.kind=TA_WORD, .text=ta_text("index")}, &index_key, NULL) ||
        !ta_intern_string(reader, body, (ta_token){.kind=TA_WORD, .text=ta_text("exec")}, &exec_key, NULL) ||
        !ta_intern_string(reader, body, (ta_token){.kind=TA_WORD, .text=ta_text("lastIndex")}, &last_key, NULL)) return false;
    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_SEARCH);
    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_TEST);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_empty_block(w, TA_OP_IF);
    ta_search_type(body, 0, TA_NAME_OBJECT);
    ta_search_type(body, 0, TA_NAME_FUNCTION);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_nullish_local(body, 0);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("RegExp method requires an object"))) return false;
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
    ta_index_instruction(w, TA_OP_LOCAL_SET, text);

    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_SEARCH);
    ta_empty_block(w, TA_OP_IF);
    ta_search_get(body, 0, last_key);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, previous);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, 0);
    ta_write_byte(w, TA_OP_I64_NE);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_integer(w, last_key);
    ta_box_value(body, TA_STRING);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, 0);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_WRITE);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);

    /* RegExpExec: a callable exec runs, else the built-in one (22.2.7.1). The built-in exec on a
     * RegExp whose descriptor has a DFA runs the DFA below; every other exec is dispatched. */
    ta_search_get(body, 0, exec_key);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_search_type(body, method, TA_NAME_FUNCTION);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_EXEC);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_write_byte(w, TA_OP_END);
    ta_empty_block(w, TA_OP_BLOCK); /* Ends where the DFA runs. */
    ta_empty_block(w, TA_OP_BLOCK); /* Ends where exec is dispatched. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_EXEC);
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_DESCRIPTOR);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, descriptor); /* 0 when the RegExp has no DFA. */
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_index_instruction(w, TA_OP_BR, 2);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_dispatch_one(body, (ta_protocol_call){0, method, text, TA_STRING});
    ta_index_instruction(w, TA_OP_LOCAL_SET, result);
    ta_search_type(body, result, TA_NAME_OBJECT); /* includes null */
    ta_search_type(body, result, TA_NAME_FUNCTION);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("RegExp exec must return an object or null"))) return false;
    ta_write_byte(w, TA_OP_END);
    ta_restore_search_index(body, (ta_last_index){last_key, previous});
    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_TEST);
    ta_empty_block(w, TA_OP_IF);
    ta_nullish_local(body, result);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_box_value(body, TA_BOOLEAN);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_nullish_local(body, result);
    ta_empty_block(w, TA_OP_IF);
    ta_number_constant(w, -1);
    ta_box_value(body, TA_NUMBER);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_search_get(body, result, index_key);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);

    ta_index_instruction(w, TA_OP_LOCAL_GET, text);
    ta_regex_table dynamic = {.classes = descriptor, .reverse = true};
    if (!ta_emit_matcher(reader, body, &dynamic, false)) return false;
    ta_index_instruction(w, TA_OP_LOCAL_SET, answer);
    ta_restore_search_index(body, (ta_last_index){last_key, previous});
    ta_value_is_native(body, TA_NATIVE_PROTO_REGEXP_TEST);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, answer);
    ta_number_constant(w, 0);
    ta_write_byte(w, TA_OP_F64_GE);
    ta_box_value(body, TA_BOOLEAN);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, answer);
    ta_box_value(body, TA_NUMBER);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    return !w->failed;
}

static bool ta_emit_search_protocol(ta_compilation *compilation, ta_body *body)
{
    ta_program *p = body->program;
    ta_writer *w = &body->writer;
    uint32_t method = ta_frame_local(body->function, TA_DYNAMIC), text = ta_frame_local(body->function, TA_STRING);
    uint32_t descriptor = ta_frame_local(body->function, TA_BOOLEAN);
    if (descriptor == UINT32_MAX) return false;
    ta_reader reader = {compilation, p->sources[0], 0, 0};
    ta_value_is_native(body, TA_NATIVE_PROTO_STRING_SEARCH);
    ta_empty_block(w, TA_OP_IF);
    ta_nullish_local(body, 0);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(&reader, body, TA_ERROR_TYPEERROR, ta_text("String.search requires a receiver"))) return false;
    ta_write_byte(w, TA_OP_END);
    ta_nullish_local(body, 2);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_search_method(body, 2);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_nullish_local(body, method);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_dispatch_one(body, (ta_protocol_call){2, method, 0, TA_DYNAMIC});
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
    ta_index_instruction(w, TA_OP_LOCAL_SET, text);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_VOID));
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_BOOLEAN);
    ta_compiled_pattern *empty = ta_pattern_at(p, (ta_regex_request){.pattern = ta_text("")});
    if (!empty) return false;
    ta_integer(w, empty->spelling);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
    ta_write_byte(w, TA_OP_END);
    uint32_t source = ta_frame_local(body->function, TA_STRING);
    if (source == UINT32_MAX) return false;
    ta_index_instruction(w, TA_OP_LOCAL_SET, source);
    ta_empty_block(w, TA_OP_BLOCK);
    for (ta_compiled_pattern *item = p->patterns; item; item = item->next) {
        if (!item->string_argument) continue;
        ta_integer(w, item->descriptor);
        ta_index_instruction(w, TA_OP_LOCAL_SET, descriptor);
        ta_integer(w, item->spelling);
        ta_index_instruction(w, TA_OP_LOCAL_GET, source);
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_EQUAL);
        ta_index_instruction(w, TA_OP_BR_IF, 0);
    }
    ta_index_instruction(w, TA_OP_LOCAL_GET, source);
    ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_UNCOMPILED);
    ta_index_instruction(w, TA_OP_LOCAL_SET, descriptor);
    ta_write_byte(w, TA_OP_END);
    uint32_t pattern = ta_frame_local(body->function, TA_DYNAMIC);
    if (pattern == UINT32_MAX) return false;
    ta_index_instruction(w, TA_OP_LOCAL_GET, descriptor);
    ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_NEW);
    ta_box_value(body, TA_RECORD);
    ta_index_instruction(w, TA_OP_LOCAL_SET, pattern);
    ta_search_method(body, pattern);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_dispatch_one(body, (ta_protocol_call){pattern, method, text, TA_STRING});
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    return ta_emit_regexp_methods(&reader, body);
}

/* The actual receiver is already on the stack. For guest functions the callee
 * selects the closure environment and new.target records the mode of entry. */
static void ta_forward_call(ta_body *body, bool construct)
{
    ta_program *program = body->program;
    uint32_t callee = 1u;
    if (program->table_count && !program->linked) {
        for (uint32_t i = 0; i < program->arity; ++i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee + 1 + i);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee);
        if (construct) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 0);
        else ta_box_value(body, TA_VOID);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee + program->arity + 1);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee);
        ta_call_intrinsic(body, TA_INTRINSIC_DISPATCH_SLOT);
        ta_index_instruction(&body->writer, TA_OP_CALL_INDIRECT, 0);
        ta_write_byte(&body->writer, 0);
    } else {
        if (construct) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 0);
        }
        for (uint32_t i = 0; i < program->arity + 2; ++i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, callee + i);
        ta_call_intrinsic(body, construct ? TA_INTRINSIC_CONSTRUCT_BOUND_FRAME : TA_INTRINSIC_CALL_NATIVE_FRAME);
    }
}

/* Read descriptor fields in ECMAScript order. Each Get is an ordinary WASM
 * call: a getter can suspend, modify later fields or throw before they run. */
bool ta_build_descriptor_driver(ta_program *program)
{
    static const int32_t names[] = {TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE, TA_FIELD_VALUE,
        TA_FIELD_WRITABLE, TA_FIELD_GET, TA_FIELD_SET};
    ta_function *fn = ta_generic_entry(program, 4); /* Target, canonical key, descriptor, Reflect flag. */
    if (!fn) return false;
    program->definition_driver = program->function_count;
    ta_body body = {.function = fn, .program = program, .writer = {&program->code, false}};
    ta_writer *w = &body.writer;
    size_t start = program->code.length;
    unsigned mask = ta_frame_local(fn, TA_BOOLEAN);
    for (unsigned field = 0; field < TA_DESC_COUNT; ++field) {
        unsigned value = ta_frame_local(fn, TA_DYNAMIC);
        uint64_t name = ta_tag_prefix(TA_STRING) | (uint32_t)names[field];
        ta_write_byte(w, TA_OP_I64_CONST);
        ta_write_signed64(w, name);
        ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
        ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_HAS);
        ta_write_byte(w, TA_OP_IF);
        ta_write_byte(w, TA_VOID);
        ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
        ta_write_byte(w, TA_OP_I64_CONST);
        ta_write_signed64(w, name);
        ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_READ);
        if (field == TA_DESC_ENUMERABLE || field == TA_DESC_CONFIGURABLE || field == TA_DESC_WRITABLE) {
            ta_call_intrinsic(&body, TA_INTRINSIC_VALUE_TRUTH);
            ta_box_value(&body, TA_BOOLEAN);
        }
        ta_index_instruction(w, TA_OP_LOCAL_SET, value);
        if (field == TA_DESC_GET || field == TA_DESC_SET) {
            ta_index_instruction(w, TA_OP_LOCAL_GET, value);
            ta_box_value(&body, TA_VOID);
            ta_write_byte(w, TA_OP_I64_NE);
            ta_write_byte(w, TA_OP_IF);
            ta_write_byte(w, TA_VOID);
            ta_index_instruction(w, TA_OP_LOCAL_GET, value);
            ta_call_intrinsic(&body, TA_INTRINSIC_DISPATCH_SLOT);
            ta_write_byte(w, TA_OP_DROP);
            ta_write_byte(w, TA_OP_END);
        }
        ta_index_instruction(w, TA_OP_LOCAL_GET, mask);
        ta_integer(w, 1u << field);
        ta_write_byte(w, TA_OP_I32_OR);
        ta_index_instruction(w, TA_OP_LOCAL_SET, mask);
        ta_write_byte(w, TA_OP_END);
    }
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    for (unsigned field = 0; field < TA_DESC_COUNT; ++field) ta_index_instruction(w, TA_OP_LOCAL_GET, mask + 1 + field);
    ta_index_instruction(w, TA_OP_LOCAL_GET, mask);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_call_intrinsic(&body, TA_INTRINSIC_APPLY_DESCRIPTOR);
    ta_write_byte(w, TA_OP_END);
    fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    return !w->failed;
}

/* EnumerableOwnProperties and CopyDataProperties share this loop. The
 * result and key snapshot are private, but each source descriptor is live. */
bool ta_build_own_value_driver(ta_program *program)
{
    ta_function *fn = ta_generic_entry(program, 4);
    if (!fn) return false;
    program->own_value_driver = program->function_count;
    fn->parameter_types[1] = TA_BOOLEAN; /* Destination handle. */
    fn->parameter_types[2] = TA_BOOLEAN; /* Private dense snapshot. */
    fn->result_type = TA_VOID;
    ta_body body = {.function = fn, .program = program, .writer = {&program->code, false}};
    ta_writer *w = &body.writer;
    size_t start = program->code.length;
    unsigned i = ta_frame_local(fn, TA_NUMBER), length = ta_frame_local(fn, TA_NUMBER), key = ta_frame_local(fn, TA_DYNAMIC);
    /* The private Object.assign list keeps its target in slot zero. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_integer(w, TA_VISIT_ASSIGN_SOURCES);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_write_byte(w, TA_OP_F64_CONVERT_I32_U);
    ta_index_instruction(w, TA_OP_LOCAL_SET, i);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_call_intrinsic(&body, TA_INTRINSIC_ARRAY_LENGTH);
    ta_index_instruction(w, TA_OP_LOCAL_SET, length);
    ta_write_byte(w, TA_OP_BLOCK);
    ta_write_byte(w, TA_VOID);
    ta_write_byte(w, TA_OP_LOOP);
    ta_write_byte(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_GET, i);
    ta_index_instruction(w, TA_OP_LOCAL_GET, length);
    ta_write_byte(w, TA_OP_F64_GE);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_integer(w, TA_VISIT_ASSIGN_SOURCES);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_index_instruction(w, TA_OP_LOCAL_GET, i);
    ta_call_intrinsic(&body, TA_INTRINSIC_ARRAY_READ);
    ta_call_intrinsic(&body, TA_INTRINSIC_ASSIGN_SOURCE);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_index_instruction(w, TA_OP_LOCAL_GET, i);
    ta_call_intrinsic(&body, TA_INTRINSIC_ARRAY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, key);
    ta_call_intrinsic(&body, TA_INTRINSIC_OWN_ENUMERABLE);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_VOID);
    unsigned value = ta_frame_local(fn, TA_DYNAMIC);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_SET, value);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_write_byte(w, TA_OP_I32_EQZ); /* Zero collects normalized descriptors. */
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_box_value(&body, TA_ARRAY);
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    ta_integer(w, TA_DEFINE_STAGE);
    ta_call_definition(&body, program->definition_driver - 1);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_integer(w, TA_VISIT_ASSIGN_KEYS);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_number_constant(w, 0);
    ta_call_intrinsic(&body, TA_INTRINSIC_ARRAY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_WRITE);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_index_instruction(w, TA_OP_LOCAL_GET, key);
    ta_index_instruction(w, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(&body, TA_INTRINSIC_COLLECT_OWN_VALUE);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, i);
    ta_number_constant(w, 1);
    ta_write_byte(w, TA_OP_F64_ADD);
    ta_index_instruction(w, TA_OP_LOCAL_SET, i);
    ta_index_instruction(w, TA_OP_BR, 0);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_VOID);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_call_intrinsic(&body, TA_INTRINSIC_APPLY_STAGED_PROPERTIES);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    return !w->failed;
}

/* Invoke the already-read protocol method with its original receiver. */
void ta_dispatch_no_arguments(ta_body *body, uint32_t receiver, uint32_t method)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, method);
    for (unsigned i = 0; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, 0);
    ta_call_definition(body, TA_CALL_DISPATCH);
}

/* key is a tagged constant: a fixed field's string or a well-known symbol. */
void ta_read_protocol_property(ta_body *body, uint32_t receiver, uint64_t key)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
}

/* IteratorToList(source) fills a fresh caller-owned array. GetMethod,
 * IteratorNext and the two result property reads execute as ordinary guest
 * calls. The loop backedge is fuel-metered even for a native iterator. */
bool ta_build_iterable_driver(ta_program *program)
{
    ta_function *fn = ta_generic_entry(program, 4); /* Source, result, optional Error cause source, raw list handle. */
    if (!fn) return false;
    program->iterable_driver = program->function_count;
    ta_body body = {.function = fn, .program = program, .writer = {&program->code, false}};
    ta_writer *w = &body.writer;
    size_t start = program->code.length;
    unsigned iterator = ta_frame_local(fn, TA_DYNAMIC), method = ta_frame_local(fn, TA_DYNAMIC), step = ta_frame_local(fn, TA_DYNAMIC);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 2);
    ta_box_value(&body, TA_VOID);
    ta_write_byte(w, TA_OP_I64_NE);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_CAUSE);
    ta_read_protocol_property(&body, 2, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_CAUSE);
    ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_WRITE);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_read_protocol_property(&body, 0, ta_tag_prefix(TA_SYMBOL) | (uint32_t)TA_WELL_KNOWN_ITERATOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_dispatch_no_arguments(&body, 0, method);
    ta_call_intrinsic(&body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, iterator);
    ta_read_protocol_property(&body, iterator, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_empty_block(w, TA_OP_BLOCK);
    ta_empty_block(w, TA_OP_LOOP);
    ta_dispatch_no_arguments(&body, iterator, method);
    ta_call_intrinsic(&body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, step);
    ta_read_protocol_property(&body, step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_DONE);
    ta_call_intrinsic(&body, TA_INTRINSIC_VALUE_TRUTH);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_read_protocol_property(&body, step, ta_tag_prefix(TA_STRING) | (uint32_t)TA_FIELD_VALUE);
    ta_call_intrinsic(&body, TA_INTRINSIC_ARRAY_APPEND);
    ta_write_byte(w, TA_OP_DROP);
    ta_index_instruction(w, TA_OP_BR, 0);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_write_byte(w, TA_OP_END);
    fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    return !w->failed;
}

/* Each lookup is a guest property read and each conversion is an ordinary
 * call. A getter can replace the next method, throw, or suspend the realm. */
static void ta_coercion_call(ta_body *body, uint32_t method, uint32_t hint)
{
    ta_writer *w = &body->writer;
    bool exotic = hint != UINT32_MAX;
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_index_instruction(w, TA_OP_LOCAL_GET, method);
    for (unsigned i = 0; i < body->program->arity; ++i) {
        if (exotic && !i) {
            ta_index_instruction(w, TA_OP_LOCAL_GET, hint);
            ta_box_value(body, TA_STRING);
        } else ta_box_value(body, TA_VOID);
    }
    ta_integer(w, exotic ? 1u : 0u);
    ta_call_definition(body, TA_CALL_DISPATCH);
}

static bool ta_coercion_result(ta_reader *reader, ta_body *body, uint32_t result, bool exotic)
{
    ta_writer *w = &body->writer;
    ta_index_instruction(w, TA_OP_LOCAL_SET, result);
    ta_search_type(body, result, TA_NAME_FUNCTION);
    ta_search_type(body, result, TA_NAME_OBJECT);
    ta_nullish_local(body, result);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_write_byte(w, TA_OP_I32_AND);
    ta_write_byte(w, TA_OP_I32_OR);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_integer(w, TA_HINT_TEXT);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_search_type(body, result, TA_NAME_SYMBOL);
    ta_write_byte(w, TA_OP_I32_AND);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Cannot convert a Symbol to a string"))) return false;
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, result);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    return !exotic || ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Symbol.toPrimitive returned an object"));
}

static void ta_string_hint(ta_writer *w)
{
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_integer(w, TA_HINT_STRING);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_integer(w, TA_HINT_TEXT);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_write_byte(w, TA_OP_I32_OR);
}

/* IsRegExp (ECMA-262, 7.2.8) for the search string of includes, startsWith and endsWith, before
 * ToString: an object whose Symbol.match is truthy is refused. */
static bool ta_regexp_argument(ta_reader *reader, ta_body *body, uint32_t argument)
{
    ta_writer *w = &body->writer;
    uint32_t matcher = ta_frame_local(body->function, TA_DYNAMIC);
    ta_index_instruction(w, TA_OP_LOCAL_GET, argument);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, UINT64_C(0xffffffff00000000));
    ta_write_byte(w, TA_OP_I64_AND);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_RECORD));
    ta_write_byte(w, TA_OP_I64_EQ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, argument);
    ta_integer(w, (uint32_t)TA_WELL_KNOWN_MATCH);
    ta_box_value(body, TA_SYMBOL);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, matcher);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_VOID));
    ta_write_byte(w, TA_OP_I64_NE);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, matcher);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("The search string must not be a regular expression")))
        return false;
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    return true;
}

/* ToString refuses a Symbol, whether the argument was one or its conversion made one. */
static bool ta_symbol_argument(ta_reader *reader, ta_body *body)
{
    ta_writer *w = &body->writer;
    uint32_t text = ta_frame_local(body->function, TA_DYNAMIC);
    ta_index_instruction(w, TA_OP_LOCAL_TEE, text);
    ta_search_type(body, text, TA_NAME_SYMBOL);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Cannot convert a Symbol to a string"))) return false;
    ta_write_byte(w, TA_OP_END);
    return true;
}

bool ta_build_coercion_driver(ta_compilation *compilation, ta_program *program)
{
    bool needed = false;
    for (uint32_t slot = 0; slot < program->intrinsic_count; ++slot)
        if (program->intrinsics[slot] < TA_ALL_INTRINSICS && ta_intrinsics[program->intrinsics[slot]].coerce_mask) needed = true;
    if (!needed) return true;
    uint32_t driver = program->function_count;
    ta_function *fn = ta_generic_entry(program, 2);
    if (!fn) return false;
    ta_body body = {.function=fn, .program=program, .writer={&program->code, false}};
    ta_writer *w = &body.writer;
    ta_reader reader = {compilation, program->sources[0], 0, 0};
    uint32_t method = ta_frame_local(fn, TA_DYNAMIC), result = ta_frame_local(fn, TA_DYNAMIC);
    uint32_t hint = ta_frame_local(fn, TA_STRING), default_name;
    if (!ta_intern_string(&reader, &body, (ta_token){.kind=TA_WORD, .text=ta_text("default")}, &default_name, NULL))
        return false;
    size_t start = program->code.length;
    /* An adapter can receive both an object and a primitive. Leave the
     * primitive (and the native kernels' other existing object kinds) alone. */
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, UINT64_C(0xffffffff00000000));
    ta_write_byte(w, TA_OP_I64_AND);
    ta_write_byte(w, TA_OP_I64_CONST);
    ta_write_signed64(w, ta_tag_prefix(TA_RECORD));
    ta_write_byte(w, TA_OP_I64_NE);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_integer(w, (uint32_t)TA_WELL_KNOWN_TOPRIMITIVE);
    ta_box_value(&body, TA_SYMBOL);
    ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_READ);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_nullish_local(&body, method);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_search_type(&body, method, TA_NAME_FUNCTION);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error(&reader, &body, TA_ERROR_TYPEERROR, ta_text("Symbol.toPrimitive is not callable"))) return false;
    ta_write_byte(w, TA_OP_END);
    ta_string_hint(w);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_BOOLEAN);
    ta_emit_type_name(w, TA_NAME_STRING);
    ta_write_byte(w, TA_OP_ELSE);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_integer(w, TA_HINT_DEFAULT);
    ta_write_byte(w, TA_OP_I32_EQ);
    ta_write_byte(w, TA_OP_IF);
    ta_write_byte(w, TA_BOOLEAN);
    ta_integer(w, default_name);
    ta_write_byte(w, TA_OP_ELSE);
    ta_emit_type_name(w, TA_NAME_NUMBER);
    ta_write_byte(w, TA_OP_END);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_SET, hint);
    ta_coercion_call(&body, method, hint);
    if (!ta_coercion_result(&reader, &body, result, true)) return false;
    ta_write_byte(w, TA_OP_END);
    for (unsigned second = 0; second < 2; ++second) {
        ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
        ta_string_hint(w);
        ta_write_byte(w, TA_OP_IF);
        ta_write_byte(w, TA_BOOLEAN);
        ta_integer(w, (uint32_t)(TA_NATIVE_NAME_REFERENCE + (second ? TA_NATIVE_VALUEOF : TA_NATIVE_TOSTRING)));
        ta_write_byte(w, TA_OP_ELSE);
        ta_integer(w, (uint32_t)(TA_NATIVE_NAME_REFERENCE + (second ? TA_NATIVE_TOSTRING : TA_NATIVE_VALUEOF)));
        ta_write_byte(w, TA_OP_END);
        ta_box_value(&body, TA_STRING);
        ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_READ);
        ta_index_instruction(w, TA_OP_LOCAL_SET, method);
        ta_search_type(&body, method, TA_NAME_FUNCTION);
        ta_empty_block(w, TA_OP_IF);
        ta_coercion_call(&body, method, UINT32_MAX);
        if (!ta_coercion_result(&reader, &body, result, false)) return false;
        ta_write_byte(w, TA_OP_END);
    }
    if (!ta_throw_error(&reader, &body, TA_ERROR_TYPEERROR, ta_text("Cannot convert object to a primitive"))) return false;
    ta_write_byte(w, TA_OP_END);
    fn->code = (ta_bytes){program->code.data + start, program->code.length - start};

    for (uint32_t slot = 0; slot < program->intrinsic_count; ++slot) {
        unsigned id = program->intrinsics[slot];
        if (id >= TA_ALL_INTRINSICS) continue;
        unsigned mask = ta_intrinsics[id].coerce_mask;
        if (!mask) continue;
        unsigned signature = ta_intrinsics[id].type, count = ta_signatures[signature].count;
        if (!count || !(fn = ta_generic_entry(program, count))) return false;
        program->coercions[id] = (uint16_t)program->function_count;
        fn->result_type = ta_signatures[signature].result;
        ta_copy(fn->parameter_types, ta_signatures[signature].arguments, count);
        body.function = fn;
        start = program->code.length;
        for (unsigned i = 0; i < count; ++i) {
            ta_index_instruction(w, TA_OP_LOCAL_GET, i);
            if (!(mask & (1u << i))) continue;
            unsigned argument_hint = ta_intrinsics[id].coerce_hint[i];
            if (id >= TA_INTRINSIC_STRING_INCLUDES && id <= TA_INTRINSIC_STRING_ENDS_WITH && i == 1 &&
                !ta_regexp_argument(&reader, &body, i)) return false;
            ta_integer(w, argument_hint);
            ta_call_definition(&body, driver);
            if (argument_hint == TA_HINT_TEXT && !ta_symbol_argument(&reader, &body)) return false;
            if (id == TA_INTRINSIC_VALUE_ARITHMETIC && i == 0) {
                /* ToNumeric(lhs) can throw before any coercion of rhs. */
                unsigned number = ta_frame_local(fn, TA_DYNAMIC);
                ta_index_instruction(w, TA_OP_LOCAL_SET, number);
                ta_search_type(&body, number, TA_NAME_BIGINT);
                ta_write_byte(w, TA_OP_IF);
                ta_write_byte(w, TA_I64);
                ta_index_instruction(w, TA_OP_LOCAL_GET, number);
                ta_write_byte(w, TA_OP_ELSE);
                ta_index_instruction(w, TA_OP_LOCAL_GET, number);
                ta_call_intrinsic(&body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
                ta_box_value(&body, TA_NUMBER);
                ta_write_byte(w, TA_OP_END);
            }
        }
        ta_call_intrinsic(&body, id);
        ta_write_byte(w, TA_OP_END);
        fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    }
    return !w->failed;
}

/* Whether a library body, compiled after the dispatcher, has a `new` (a thrown TypeError): its
 * construction calls the construct entry, which the dispatcher builds only when a call needs it. */
static bool ta_source_constructs(const char *source)
{
    for (const char *at = source; *at; ++at) {
        if (at[0] != 'n' || at[1] != 'e' || at[2] != 'w' || (at[3] != ' ' && at[3] != '\n')) continue;
        char before = at == source ? ' ' : at[-1];
        if (!((before >= 'a' && before <= 'z') || (before >= 'A' && before <= 'Z') || (before >= '0' && before <= '9') ||
              before == '_' || before == '$' || before == '.')) return true;
    }
    return false;
}

bool ta_build_dispatch(ta_compilation *compilation, ta_program *program)
{
    uint32_t definitions = program->function_count;
    bool needs_dispatch = program->needs_descriptors || program->intrinsic_slots[TA_INTRINSIC_CALL_UNARY] != 0;
    for (ta_call_site *site = program->calls; site; site = site->previous)
        if (site->function >= TA_CALL_DISPATCH) needs_dispatch = true;
    for (uint32_t i = 0; i < definitions; ++i) /* A generator's generic entry is its only compiled body. */
        if (program->addressed[i] && program->functions[i].generator) needs_dispatch = true;
    if (!needs_dispatch && !program->closure_count) {
        /* Identity comparisons, collection keys and proven direct calls need
         * a valid identity but never enter a generic body. */
        for (uint32_t i = 0; i < definitions; ++i) {
            if (!program->addressed[i]) continue;
            uint32_t slot = TA_FIRST_GUEST_SLOT + i;
            ta_function *fn = &program->functions[i];
            ta_reader reader = {compilation, program->sources[fn->source], fn->source, fn->body};
            ta_body body = {.program = program, .function = fn};
            if (!ta_describe_callable(&reader, &body, fn, fn)) return false;
            program->table_functions[slot] = i + 1;
            program->table_count = slot + 1;
        }
        return true;
    }
    /* Compiling one generic entry may take the address of another definition. */
    bool extended;
    do {
        extended = false;
        for (uint32_t i = 0; i < definitions + program->closure_count; ++i) {
            uint32_t slot = TA_FIRST_GUEST_SLOT + i;
            if (!program->addressed[i] || program->table_functions[slot]) continue;
            /* The entry first: adding it may move the function table. */
            ta_function *fn = ta_generic_entry(program, program->arity + 4u);
            if (!fn) return false;
            ta_lexical *lexical = i < definitions ? NULL : program->closures[i - definitions];
            const ta_function *source = lexical ? &lexical->source : &program->functions[i];
            fn->source = source->source;
            fn->name = source->name;
            fn->end = source->end;
            program->table_functions[slot] = program->function_count;
            if (slot >= program->table_count) program->table_count = slot + 1;
            ta_body body = {.function = fn, .generic_source = source, .lexical = lexical, .owner = i, .program = program, .writer = {&program->code, false}};
            ta_reader reader = {compilation, program->sources[source->source], source->source, source->body};
            if (!ta_describe_callable(&reader, &body, source, fn)) return false;
            size_t start = program->code.length;
            if (!ta_compile_body(&reader, &body)) return false;
            fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
            extended = true;
        }
    } while (extended);
    ta_body body = {.program = program, .writer = {&program->code, false}};
    bool constructs = program->dynamic_visitors; /* The visitor can construct a custom species. */
    for (ta_call_site *site = program->calls; site; site = site->previous)
        if (site->function == UINT32_MAX ||
            (site->function >= TA_CALL_LOWERED && ta_source_constructs(ta_lowered_visitors[site->function - TA_CALL_LOWERED].source)))
            constructs = true;
    if (program->table_count) {
        /* Both native imports borrow the same operand window. They interpret
         * its first lane as either an ordinary receiver or newTarget. */
        ta_function *fn = ta_generic_entry(program, program->arity + 4u);
        if (!fn) return false;
        program->table_functions[1] = program->function_count;
        size_t start = program->code.length;
        if (constructs) {
            ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, program->arity + 2);
            ta_box_value(&body, TA_VOID);
            ta_write_byte(&body.writer, TA_OP_I64_EQ);
            ta_write_byte(&body.writer, TA_OP_IF);
            ta_write_byte(&body.writer, TA_I64);
        }
        for (unsigned mode = 0; mode < (constructs ? 2u : 1u); ++mode) {
            if (mode) ta_write_byte(&body.writer, TA_OP_ELSE);
            if (mode) ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, 0); /* allocated receiver */
            ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, mode ? program->arity + 2 : 0);
            ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, program->arity + 1);
            for (uint32_t i = 0; i < program->arity; ++i)
                ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, i + 1);
            ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, program->arity + 3);
            ta_call_intrinsic(&body, mode ? TA_INTRINSIC_CONSTRUCT_BOUND_FRAME : TA_INTRINSIC_CALL_NATIVE_FRAME);
        }
        if (constructs) ta_write_byte(&body.writer, TA_OP_END);
        ta_write_byte(&body.writer, TA_OP_END);
        fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    }
    program->dispatch = program->function_count;
    ta_function *dispatch = ta_generic_entry(program, program->arity + 3u);
    if (!dispatch) return false;
    size_t start = program->code.length;
    body.function = dispatch;
    if (program->regex_objects && !ta_emit_search_protocol(compilation, &body)) return false;
    ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, 0);
    ta_forward_call(&body, false);
    ta_write_byte(&body.writer, TA_OP_END);
    dispatch->code = (ta_bytes){program->code.data + start, program->code.length - start};
    if (constructs) {
        /* Callee and all arguments are already evaluated. The saved
         * receiver survives a thrown exception, fuel boundary or host call
         * under the same WASM frame rules as ordinary JavaScript calls. */
        program->construct = program->function_count;
        ta_function *fn = ta_generic_entry(program, program->arity + 3u);
        if (!fn) return false;
        start = program->code.length;
        fn->local_types[fn->local_count++] = TA_DYNAMIC;
        ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, 1);
        ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, 0);
        ta_call_intrinsic(&body, TA_INTRINSIC_CONSTRUCT_WITH_TARGET);
        ta_index_instruction(&body.writer, TA_OP_LOCAL_TEE, fn->parameter_count);
        ta_index_instruction(&body.writer, TA_OP_LOCAL_GET, fn->parameter_count);
        ta_forward_call(&body, true);
        ta_call_intrinsic(&body, TA_INTRINSIC_CONSTRUCT_RESULT);
        ta_write_byte(&body.writer, TA_OP_END);
        fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    }
    return !body.writer.failed;
}

/* Guest frames preserve a suspended loop and callback across effects and fuel
 * boundaries. Runtime-selected methods share one loop. Proven static calls
 * can also link a typed loop from the same method definitions. */
static bool ta_compile_visitor(ta_compilation *compilation, ta_program *p,
                               ta_tinyscript_compiler *scanner, uint32_t source,
                               const char *code, uint8_t result_type, uint32_t reducer)
{
    if (!ta_reserve_functions(p, p->function_count + 1)) return false;
    ta_function *fn = &p->functions[p->function_count++];
    compilation->sources[source] = (ta_tinyscript_source){ta_text("Array.prototype.ts"), ta_text(code)};
    ta_tokens *tokens = p->sources[source];
    *tokens = (ta_tokens){0};
    if (!ta_scan(scanner, (ta_scan_request){compilation, tokens, source})) return false;
    ta_reader reader = {compilation, tokens, source, 0};
    fn->source = source;
    if (!ta_expect(&reader, "function") || !ta_signature(&reader, fn)) return false;
    reader.position = fn->body;
    ta_body body = {.function = fn, .program = p, .owner = UINT32_MAX, .library = true, .reducer = reducer,
        .private_disabled = true, .writer = {&p->code, false}};
    size_t start = p->code.length;
    if (!ta_compile_body(&reader, &body) || fn->result_type != result_type) return false;
    fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
    return true;
}

/* Whether name starts with member. */
static bool ta_member_prefix(const char *member, const char *name)
{
    unsigned i = 0;
    while (member[i] && member[i] == name[i]) ++i;
    return !member[i];
}

/* Whether the program names a member that reaches a lowered body of the wider visitor: one of the
 * visitor's names that starts with the body's member (replaceAll reaches @@replace), or the String or Number global. */
static bool ta_lowered_named(const ta_program *p, const char *member)
{
    _Static_assert(TA_WIDE_VISITOR_NAMES <= 64, "one bit per name of the wider visitor");
    if (p->names_string && ta_member_prefix(member, "String")) return true;
    if (p->names_number && ta_member_prefix(member, "Number")) return true;
    for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k)
        if ((p->wide_named >> k & 1u) && ta_member_prefix(member, ta_wide_visitor_names[k])) return true;
    return false;
}

static void ta_library_text(ta_buffer *units, const char *text)
{
    for (; *text; ++text, units->length += 2)
        if (units->length + 2 <= units->capacity) {
            units->data[units->length] = (uint8_t)*text;
            units->data[units->length + 1] = 0;
        }
}

void ta_library_source(ta_buffer *units)
{
    ta_library_text(units, "return [");
    for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k) {
        /* String and Number are named by their calls below; search's body makes a regexp, which a
         * linked image cannot hold, so it keeps its stub; a @@ name is reached by its method's. */
        const char *name = ta_wide_visitor_names[k];
        if (name[0] == '@' || ta_equal(ta_text(name), ta_text("search")) || ta_equal(ta_text(name), ta_text("String")) ||
            ta_equal(ta_text(name), ta_text("Number"))) continue;
        ta_library_text(units, "x.");
        ta_library_text(units, name);
        ta_library_text(units, ",");
    }
    ta_library_text(units, "String(x), Number(x)];");
}

bool ta_build_visitors(ta_compilation *compilation, ta_program *p,
                              ta_tinyscript_compiler *scanner, uint32_t source)
{
    if (p->dispatch && p->dynamic_visitors) {
        p->species_result = p->function_count;
        if (!ta_compile_visitor(compilation, p, scanner, source, ta_species_result, TA_DYNAMIC, 0)) return false;
    }
    typedef struct { uint32_t key, index; } ta_visitor_entry;
    uint32_t sites = 0, count = 0;
    for (ta_call_site *call = p->calls; call; call = call->previous)
        if (call->function >= TA_CALL_VISITOR && call->function != UINT32_MAX) ++sites;
    ta_visitor_entry *entries = sites ? ta_allocate(p->scratch, sites * sizeof *entries, _Alignof(ta_visitor_entry)) : NULL;
    if (sites && !entries) return false;
    for (ta_call_site *call = p->calls; call; call = call->previous) {
        if (call->function < TA_CALL_VISITOR || call->function == UINT32_MAX) continue;
        uint32_t key = call->function, entry = 0;
        while (entry < count && entries[entry].key != key) ++entry;
        if (entry < count) { call->function = entries[entry].index; continue; }
        call->function = p->function_count;
        entries[count].key = key;
        entries[count++].index = call->function;
        /* A lowered body is the guest half of a native member (d-library-bodies). */
        if (key >= TA_CALL_LOWERED) {
            if (!ta_compile_visitor(compilation, p, scanner, source, ta_lowered_visitors[key - TA_CALL_LOWERED].source, TA_DYNAMIC, 0))
                return false;
            continue;
        }
        key -= TA_CALL_VISITOR;
        uint32_t method = key % TA_ARRAY_VISITORS, reducer = key / TA_ARRAY_VISITORS;
        const char *code = reducer ? ta_array_visitors[method].numeric : ta_array_visitors[method].source;
        if (!ta_compile_visitor(compilation, p, scanner, source, code, ta_array_visitors[method].result, reducer)) return false;
    }
    for (uint32_t i = 0; p->promise_source && i < p->definitions; ++i) /* Each driver's module has one function. */
        if (p->functions[i].source + 1 == p->promise_source) p->promise_driver = i + 1;
        else if (p->functions[i].source + 1 == p->async_generator_source) p->async_generator_driver = i + 1;
    if (p->dispatch && p->dynamic_visitors) {
        /* The wider visitor only where the program names one of its members: elsewhere
         * the program compiles exactly the visitor it did before. */
        const char *visitor = p->extended_visitors ? ta_wide_visitors : ta_dynamic_visitors;
        /* A lowered member the wider visitor calls by name follows it, its signature (list, callback, option): any
         * declared before the call is read. Parsed after the visitor, it reuses the parser memory the visitor freed. */
        uint32_t next = p->function_count + 1;
        for (unsigned k = 0; p->extended_visitors && k < TA_LOWERED_COUNT; ++k) {
            if (!ta_lowered_visitors[k].wide) continue;
            if (!ta_reserve_functions(p, next + 1)) return false;
            ta_function *fn = &p->functions[next];
            *fn = (ta_function){.parameter_count = 3, .result_type = TA_DYNAMIC};
            fn->parameter_types[0] = fn->parameter_types[1] = fn->parameter_types[2] = TA_DYNAMIC;
            p->wide_lowered[k] = next++;
        }
        p->array_visitor = p->function_count + 1;
        if (!ta_compile_visitor(compilation, p, scanner, source, visitor, TA_DYNAMIC, 0)) return false;
        if (p->function_count != p->array_visitor) return false;
        for (unsigned k = 0; p->extended_visitors && k < TA_LOWERED_COUNT; ++k) {
            if (!ta_lowered_visitors[k].wide) continue;
            p->functions[p->function_count] = (ta_function){0};
            const char *body = ta_lowered_named(p, ta_lowered_visitors[k].member) ? ta_lowered_visitors[k].source : ta_lowered_visitors[k].stub;
            if (!ta_compile_visitor(compilation, p, scanner, source, body, TA_DYNAMIC, 0)) return false;
        }
    }
    return true;
}
