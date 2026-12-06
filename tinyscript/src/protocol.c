/* Generated protocol drivers: dispatch, search, descriptor, own-value, iterable, coercion and
 * visitor functions emitted as WASM. */
#include "lower-tree.h"

void ta_dispatch_one(ta_body *body, ta_protocol_call call)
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

void ta_search_method(ta_body *body, uint32_t pattern)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, pattern);
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, TA_WELL_KNOWN_SEARCH);
    ta_box_value(body, TA_SYMBOL);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
}

void ta_value_is_native(ta_body *body, unsigned id)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 1);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NATIVE) | id);
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
}

void ta_nullish_local(ta_body *body, uint32_t slot)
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

/* ToString's TypeError for a Symbol in the local (7.1.17), before TA_INTRINSIC_VALUE_TO_STRING, which
 * converts one as String(value) does. */
static bool ta_refuse_symbol(ta_place *reader, ta_body *body, uint32_t local)
{
    ta_search_type(body, local, TA_NAME_SYMBOL);
    ta_empty_block(&body->writer, TA_OP_IF);
    if (!ta_throw_error((ta_emitter){reader, body}, TA_ERROR_TYPEERROR, ta_text("Cannot convert a Symbol to a string"))) return false;
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

static bool ta_emit_regexp_methods(ta_place *reader, ta_body *body)
{
    ta_writer *w = &body->writer;
    uint32_t text = ta_frame_local(body->program->scratch, body->function, TA_STRING);
    uint32_t method = ta_frame_local(body->program->scratch, body->function, TA_DYNAMIC);
    uint32_t result = ta_frame_local(body->program->scratch, body->function, TA_DYNAMIC);
    uint32_t previous = ta_frame_local(body->program->scratch, body->function, TA_DYNAMIC);
    uint32_t descriptor = ta_frame_local(body->program->scratch, body->function, TA_BOOLEAN);
    uint32_t answer = ta_frame_local(body->program->scratch, body->function, TA_NUMBER);
    uint32_t index_key, exec_key, last_key;
    if (answer == UINT32_MAX ||
        !ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = (ta_literal){.kind=TA_WORD, .text=ta_text("index")}}, &index_key) ||
        !ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = (ta_literal){.kind=TA_WORD, .text=ta_text("exec")}}, &exec_key) ||
        !ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = (ta_literal){.kind=TA_WORD, .text=ta_text("lastIndex")}}, &last_key)) return false;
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
    if (!ta_throw_error((ta_emitter){reader, body}, TA_ERROR_TYPEERROR, ta_text("RegExp method requires an object"))) return false;
    ta_write_byte(w, TA_OP_END);
    if (!ta_refuse_symbol(reader, body, 2)) return false;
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
    if (!ta_throw_error((ta_emitter){reader, body}, TA_ERROR_TYPEERROR, ta_text("RegExp exec must return an object or null"))) return false;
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
    if (!ta_emit_matcher((ta_emitter){reader, body}, &dynamic, false)) return false;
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
    uint32_t method = ta_frame_local(body->program->scratch, body->function, TA_DYNAMIC), text = ta_frame_local(body->program->scratch, body->function, TA_STRING);
    uint32_t descriptor = ta_frame_local(body->program->scratch, body->function, TA_BOOLEAN);
    if (descriptor == UINT32_MAX) return false;
    ta_place reader = {compilation, p->sources[0], 0, 0};
    ta_value_is_native(body, TA_NATIVE_PROTO_STRING_SEARCH);
    ta_empty_block(w, TA_OP_IF);
    ta_nullish_local(body, 0);
    ta_empty_block(w, TA_OP_IF);
    if (!ta_throw_error((ta_emitter){&reader, body}, TA_ERROR_TYPEERROR, ta_text("String.search requires a receiver"))) return false;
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
    if (!ta_refuse_symbol(&reader, body, 0) || !ta_refuse_symbol(&reader, body, 2)) return false;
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
    uint32_t source = ta_frame_local(body->program->scratch, body->function, TA_STRING);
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
    uint32_t pattern = ta_frame_local(body->program->scratch, body->function, TA_DYNAMIC);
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


/* Read descriptor fields in ECMAScript order (the descriptor driver in the spec). */
bool ta_build_descriptor_driver(ta_program *program)
{
    if (!ta_driver_descriptor(program)) return false;
    program->definition_driver = program->function_count;
    return true;
}

/* EnumerableOwnProperties and CopyDataProperties share this loop. The
 * result and key snapshot are private, but each source descriptor is live. */
bool ta_build_own_value_driver(ta_program *program)
{
    if (!ta_driver_own_value(program, (ta_driver_own_value_parameters){.descriptor = program->definition_driver - 1})) return false;
    program->own_value_driver = program->function_count;
    return true;
}

/* IteratorToList(source) fills a fresh caller-owned array. GetMethod,
 * IteratorNext and the two result property reads execute as ordinary guest
 * calls. The loop backedge is fuel-metered even for a native iterator. */
bool ta_build_iterable_driver(ta_program *program)
{
    if (!ta_driver_iterable(program, (ta_driver_iterable_parameters){.padding = program->arity})) return false;
    program->iterable_driver = program->function_count;
    return true;
}

/* A coercion message or name interned as a string literal: its offset, or UINT32_MAX. */
static uint32_t ta_coercion_string(ta_place *reader, ta_body *body, const char *text)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){reader, body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text(text)}}, &offset)) return UINT32_MAX;
    return offset;
}

/* What an adapter shares: the coercion driver's index and the messages its checks throw. */
typedef struct {
    uint32_t driver, symbol_message, regexp_message;
} ta_coercion_adapter;

/* Where an adapter's argument is: the adapter, its intrinsic and the argument's index. */
typedef struct {
    ta_function *function;
    uint32_t id, index;
} ta_adapter_place;

/* An intrinsic's argument as its adapter passes it: converted by the driver with the intrinsic's
 * hint, then checked as the intrinsic needs (the fragments coerced_argument, symbol_refused,
 * numeric_operand and regexp_refused). */
static uint32_t ta_adapter_argument(ta_ir *ir, ta_adapter_place place, const ta_coercion_adapter *adapter)
{
    uint32_t index = place.index, id = place.id;
    unsigned hint = ta_intrinsics[id].coerce_hint[index];
    uint32_t value = ta_ir_coerced_argument(ir, (ta_ir_coerced_argument_parameters){.argument = index, .hint = (int32_t)hint, .driver = adapter->driver});
    if (hint == TA_HINT_TEXT)
        value = ta_ir_symbol_refused(ir, (ta_ir_symbol_refused_parameters){.value = value, .text = ta_frame_local(ir->arena, place.function, TA_DYNAMIC), .message = (int32_t)adapter->symbol_message});
    if (id == TA_INTRINSIC_VALUE_ARITHMETIC && index == 0)
        value = ta_ir_numeric_operand(ir, (ta_ir_numeric_operand_parameters){.value = value, .number = ta_frame_local(ir->arena, place.function, TA_DYNAMIC)});
    if (id >= TA_INTRINSIC_STRING_INCLUDES && id <= TA_INTRINSIC_STRING_ENDS_WITH && index == 1) {
        uint32_t checked = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
        ta_ir_attach(ir, checked, ta_ir_regexp_refused(ir, (ta_ir_regexp_refused_parameters){.argument = index, .matcher = ta_frame_local(ir->arena, place.function, TA_DYNAMIC), .message = (int32_t)adapter->regexp_message}));
        ta_ir_attach(ir, checked, value);
        value = checked;
    }
    return value;
}

/* An intrinsic's coercion adapter: a function of the intrinsic's signature that converts the
 * arguments its coerce mask names and calls it. Its shape is the intrinsic table's (the
 * signature, the mask, the hints), so the tree is put together here from the spec's fragments
 * (d-coercion-adapters). */
static bool ta_build_coercion_adapter(ta_program *program, unsigned id, const ta_coercion_adapter *adapter)
{
    unsigned signature = ta_intrinsics[id].type, count = ta_signatures[signature].count, mask = ta_intrinsics[id].coerce_mask;
    ta_function *fn = count ? ta_generic_entry(program, count) : NULL;
    if (fn == NULL) return false;
    program->coercions[id] = (uint16_t)program->function_count;
    fn->result_type = ta_signatures[signature].result;
    ta_copy(fn->parameter_types, ta_signatures[signature].arguments, count);
    ta_body body = {.function = fn, .program = program, .writer = {&program->code, false}};
    size_t start = program->code.length;
    ta_ir tree;
    ta_ir *ir = &tree;
    ta_ir_begin(ir, program->scratch);
    uint8_t result = fn->result_type == TA_I64 ? TA_DYNAMIC : fn->result_type;
    ir->result = result;
    uint32_t call = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = id, .type = result});
    for (uint32_t index = 0; index < count; ++index) {
        uint8_t type = fn->parameter_types[index];
        ta_ir_attach(ir, call, mask & (1u << index) ? ta_adapter_argument(ir, (ta_adapter_place){fn, id, index}, adapter) :
            ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index, .type = type == TA_I64 ? TA_DYNAMIC : type}));
    }
    bool emitted = ta_ir_optimize(ir, &call) && ta_ir_represent(ir) &&
        ta_ir_rewrite(ir, &call) && ta_ir_emit(ir, &body, call);
    if (emitted) (void)ta_ir_emit_bc(ir, &body, call);
    ta_ir_end(ir);
    ta_write_byte(&body.writer, TA_OP_END);
    fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
    return emitted && !body.writer.failed;
}

/* ToPrimitive for the native intrinsics that convert their arguments: the coercion driver (in the
 * spec) and an adapter per such intrinsic the program imports. */
bool ta_build_coercion_driver(ta_compilation *compilation, ta_program *program)
{
    bool needed = false;
    for (uint32_t slot = 0; slot < program->intrinsic_count; ++slot)
        if (program->intrinsics[slot] < TA_ALL_INTRINSICS && ta_intrinsics[program->intrinsics[slot]].coerce_mask) needed = true;
    if (!needed) return true;
    ta_place reader = {compilation, program->sources[0], 0, 0};
    ta_body strings = {.program = program};
    ta_driver_coercion_parameters coercion = {
        .padding = program->arity,
        .rest = program->arity - 1u,
        .default_name = (int32_t)ta_coercion_string(&reader, &strings, "default"),
        .not_callable = (int32_t)ta_coercion_string(&reader, &strings, "Symbol.toPrimitive is not callable"),
        .symbol_string = (int32_t)ta_coercion_string(&reader, &strings, "Cannot convert a Symbol to a string"),
        .returned_object = (int32_t)ta_coercion_string(&reader, &strings, "Symbol.toPrimitive returned an object"),
        .no_primitive = (int32_t)ta_coercion_string(&reader, &strings, "Cannot convert object to a primitive"),
    };
    ta_coercion_adapter adapter = {program->function_count, (uint32_t)coercion.symbol_string, UINT32_MAX};
    if ((uint32_t)coercion.no_primitive == UINT32_MAX || (uint32_t)coercion.default_name == UINT32_MAX ||
        (uint32_t)coercion.not_callable == UINT32_MAX || adapter.symbol_message == UINT32_MAX ||
        (uint32_t)coercion.returned_object == UINT32_MAX || !ta_driver_coercion(program, coercion))
        return false;
    program->exception_tag = true;
    for (uint32_t slot = 0; slot < program->intrinsic_count; ++slot) {
        unsigned id = program->intrinsics[slot];
        if (id >= TA_ALL_INTRINSICS || !ta_intrinsics[id].coerce_mask) continue;
        if (id >= TA_INTRINSIC_STRING_INCLUDES && id <= TA_INTRINSIC_STRING_ENDS_WITH && adapter.regexp_message == UINT32_MAX &&
            (adapter.regexp_message = ta_coercion_string(&reader, &strings, "The search string must not be a regular expression")) == UINT32_MAX)
            return false;
        if (!ta_build_coercion_adapter(program, id, &adapter)) return false;
    }
    return true;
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

bool ta_build_dispatch(ta_compilation *compilation, const struct ta_tree_unit *unit, ta_program *program)
{
    uint32_t definitions = program->function_count;
    /* A generator's or async function's body is lowered only as its generic entry (lower-tree.c),
     * so one of the program's that nothing calls gets an entry too: its early errors are reported
     * like any function's. Not a body the compiler makes (the module steps' async body has no source
     * text of its own), nor the library's (the drivers' modules, a builtin module's wrapper). */
    for (uint32_t i = 0; i < program->definitions; ++i) {
        const ta_function *fn = &program->functions[i];
        if (!fn->generator || fn->exported || !fn->body) continue;
        const uint8_t *text = compilation->sources[fn->source].text.data;
        if (text == ta_host_source || text == ta_compiler_source) continue;
        program->addressed[i] = true;
    }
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
            ta_place reader = {compilation, program->sources[fn->source], fn->source, fn->body};
            ta_body body = {.program = program, .function = fn};
            if (!ta_describe_callable((ta_emitter){&reader, &body}, fn, fn)) return false;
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
            fn->rebound = source->rebound; /* A rebound function's entry is no name to call by either. */
            fn->end = source->end;
            program->table_functions[slot] = program->function_count;
            if (slot >= program->table_count) program->table_count = slot + 1;
            ta_body body = {.function = fn, .generic_source = source, .lexical = lexical, .owner = i, .program = program, .writer = {&program->code, false}};
            ta_place reader = {compilation, program->sources[source->source], source->source, source->body};
            if (!ta_describe_callable((ta_emitter){&reader, &body}, source, fn)) return false;
            if (lexical && lexical->implicit_derived) fn->argument_reach = 0; /* It passes them all to super. */
            size_t start = program->code.length;
            if (!ta_tree_function(unit, &reader, &body)) return false;
            fn->code = (ta_bytes){program->code.data + start, program->code.length - start};
            extended = true;
        }
    } while (extended);
    bool constructs = program->dynamic_visitors; /* The visitor can construct a custom species. */
    for (ta_call_site *site = program->calls; site; site = site->previous)
        if (site->function == UINT32_MAX ||
            (site->function >= TA_CALL_LOWERED && ta_source_constructs(ta_lowered_visitors[site->function - TA_CALL_LOWERED].source)))
            constructs = true;
    if (program->table_count) {
        /* Both native imports borrow the same operand window. They interpret
         * its first lane as either an ordinary receiver or newTarget. */
        uint32_t arity = program->arity;
        bool built = constructs ?
            ta_driver_native_construct_entry(program, (ta_driver_native_construct_entry_parameters){
                .width = arity + 4u, .arity = arity, .callee = arity + 1u, .new_target = arity + 2u, .count = arity + 3u}) :
            ta_driver_native_entry(program, (ta_driver_native_entry_parameters){
                .width = arity + 4u, .arity = arity, .callee = arity + 1u, .count = arity + 3u});
        if (!built) return false;
        program->table_functions[1] = program->function_count;
    }
    /* The actual receiver is already on the stack. For guest functions the callee
     * selects the closure environment and new.target records the mode of entry. */
    bool table = program->table_count && !program->linked;
    program->dispatch = program->function_count;
    ta_function *dispatch = ta_generic_entry(program, program->arity + 3u);
    if (!dispatch) return false;
    ta_body body = {.function = dispatch, .program = program, .writer = {&program->code, false}};
    size_t start = program->code.length;
    /* The search protocol stays a C hook before the driver's tree: it depends on the program's
     * patterns (d-dispatch-hook). */
    if ((program->regex_objects && !ta_emit_search_protocol(compilation, &body)) ||
        !ta_driver_dispatch_body(&body, (ta_driver_dispatch_parameters){
            .width = program->arity + 3u, .arity = program->arity, .window = program->arity + 1u, .count = program->arity + 2u, .table = table}))
        return false;
    ta_write_byte(&body.writer, TA_OP_END);
    dispatch->code = (ta_bytes){program->code.data + start, program->code.length - start};
    if (program->regex_objects) dispatch->bc_code = (ta_bytes){0}; /* Its register code lacks the hook. */
    if (constructs) {
        /* Callee and all arguments are already evaluated. The saved
         * receiver survives a thrown exception, fuel boundary or host call
         * under the same WASM frame rules as ordinary JavaScript calls. */
        program->construct = program->function_count;
        if (!ta_driver_construct(program, (ta_driver_construct_parameters){
                .width = program->arity + 3u, .arity = program->arity, .window = program->arity + 1u, .count = program->arity + 2u, .table = table}))
            return false;
    }
    return !body.writer.failed;
}

/* A visitor the library lowers: its source text and the reducer it specializes (0: none). */
typedef struct {
    const char *code;
    uint32_t reducer;
} ta_visitor_code;

/* Guest frames preserve a suspended loop and callback across effects and fuel
 * boundaries. Runtime-selected methods share one loop. Proven static calls
 * can also link a typed loop from the same method definitions. Each visitor is
 * TypeScript of the library's own source, lowered from its tree like any function,
 * with the library's names (lower-tree-library.c). */
/* The visitor's one function declaration, read while its tree is alive: its signature. */
typedef struct {
    ta_compilation *compilation;
    ta_function *function;
} ta_visitor_reading;

static bool ta_visitor_signature(const ta_source_tree *tree, void *context)
{
    const ta_visitor_reading *reading = context;
    ta_syntax_node node = {tree->syntax, {0}};
    tinyparse_tree_cursor_init(&node.storage, tree->syntax->tree);
    for (bool more = ta_node_first(&node); more; more = ta_node_next(&node))
        if (ta_node_symbol(&node) == TA_GRAMMAR_function_declaration) {
            reading->function->text_start = ta_node_start(&node);
            reading->function->text_end = ta_node_end(&node);
            return ta_signature(&(ta_signature_request){reading->compilation, tree, &node}, reading->function);
        }
    return false;
}

static bool ta_compile_visitor(const ta_tree_unit *unit, ta_program *p, ta_visitor_code visitor)
{
    ta_compilation *compilation = unit->compilation;
    uint32_t source = compilation->source_count;
    if (!ta_reserve_functions(p, p->function_count + 1)) return false;
    ta_function *fn = &p->functions[p->function_count++];
    compilation->sources[source] = (ta_tinyscript_source){ta_text("Array.prototype.ts"), ta_text(visitor.code)};
    ta_source_facts *facts = p->sources[source];
    *facts = (ta_source_facts){0};
    /* Each visitor's text replaces the last one's under the same source, so the scan's tree replaces
     * the kept one (ta_tree_hold compares texts). */
    fn->source = source;
    ta_place place = {compilation, facts, source, 0};
    if (!ta_scan(unit->scanner, (ta_scan_request){compilation, facts, source, ta_visitor_signature, &(ta_visitor_reading){compilation, fn}}))
        return compilation->status != TA_TINYSCRIPT_OK ? false : ta_error(&place, "an array method's visitor declares no function");
    /* Its callers are emitted with the declared signature (ta_array_visitors' result, wide_lowered's
     * three tagged parameters): nothing is inferred. */
    uint8_t declared = fn->result_type;
    fn->infer_result = false;
    fn->inferred_parameters = 0;
    place.offset = fn->body;
    ta_body body = {.function = fn, .program = p, .owner = UINT32_MAX, .library = true, .reducer = visitor.reducer,
        .writer = {&p->code, false}};
    size_t start = p->code.length;
    if (!ta_tree_function(unit, &place, &body)) return false;
    if (fn->result_type != declared) return ta_error(&place, "an array method's visitor returns another type than it declares");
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
    _Static_assert(TA_WIDE_VISITOR_NAMES <= 128, "one bit per name of the wider visitor");
    /* The Proxy internal methods (Proxy.handler.ownKeys, ...) go with the proxy family (d-intrinsic-families). */
    if (ta_member_prefix("handler.", member)) return (p->families & TA_FAMILY_PROXY) != 0;
    if (p->names_string && ta_member_prefix(member, "String")) return true;
    if (p->names_number && ta_member_prefix(member, "Number")) return true;
    for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k)
        if ((p->wide_named[k / 64] >> k % 64 & 1u) && ta_member_prefix(member, ta_wide_visitor_names[k])) return true;
    return false;
}

void ta_note_wide_names(ta_program *p, const ta_name_use *use)
{
    ta_bytes name = use->name;
    if (!use->after_dot && ta_equal(name, ta_text("String"))) p->names_string = true;
    if (!use->after_dot && ta_equal(name, ta_text("Number"))) p->names_number = true;
    if (!use->after_dot || name.length >= 32 || !(TA_WIDE_VISITOR_LENGTHS >> name.length & 1u)) {
        if (!use->after_dot || !use->of_json || use->called) return;
    }
    /* A JSON native read as a value links its guest half under its method's name. */
    const char *json = !use->called && use->of_json ?
        (ta_equal(name, ta_text("parse")) ? "jsonParse" : ta_equal(name, ta_text("stringify")) ? "jsonStringify" : NULL) : NULL;
    for (unsigned k = 0; k < TA_WIDE_VISITOR_NAMES; ++k)
        if (ta_equal(name, ta_text(ta_wide_visitor_names[k])) || (json && ta_equal(ta_text(json), ta_text(ta_wide_visitor_names[k])))) {
            /* Object.keys, Reflect.ownKeys and the own-property listings have bodies only for a Proxy: their
             * names link the visitor only in a program that can reach one, so map.keys() alone links nothing
             * (ta_note_proxy_names). */
            static const char *const proxy_only[] = {"keys", "values", "entries", "ownKeys", "getOwnPropertyNames", "getOwnPropertySymbols",
                "getOwnPropertyDescriptor", "getOwnPropertyDescriptors"};
            bool gated = false;
            for (size_t i = 0; i < sizeof proxy_only / sizeof proxy_only[0]; ++i) gated = gated || ta_equal(name, ta_text(proxy_only[i]));
            if (gated) {
                p->proxy_named[k / 64] |= UINT64_C(1) << k % 64;
                continue;
            }
            p->extended_visitors = true;
            p->wide_named[k / 64] |= UINT64_C(1) << k % 64;
        }
}

void ta_note_proxy_names(ta_program *p)
{
    if (!(p->families & TA_FAMILY_PROXY) || !(p->proxy_named[0] | p->proxy_named[1])) return;
    p->wide_named[0] |= p->proxy_named[0];
    p->wide_named[1] |= p->proxy_named[1];
    p->extended_visitors = true;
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
    /* Proxy links the proxy family's bodies (the Proxy internal methods, d-intrinsic-families). */
    ta_library_text(units, "String(x), Number(x), Proxy];");
}

bool ta_build_visitors(const ta_tree_unit *unit, ta_program *p)
{
    if (p->dispatch && p->dynamic_visitors) {
        p->species_result = p->function_count;
        if (!ta_compile_visitor(unit, p, (ta_visitor_code){ta_species_result, 0})) return false;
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
            if (!ta_compile_visitor(unit, p, (ta_visitor_code){ta_lowered_visitors[key - TA_CALL_LOWERED].source, 0}))
                return false;
            continue;
        }
        key -= TA_CALL_VISITOR;
        uint32_t method = key % TA_ARRAY_VISITORS, reducer = key / TA_ARRAY_VISITORS;
        const char *code = reducer ? ta_array_visitors[method].numeric : ta_array_visitors[method].source;
        if (!ta_compile_visitor(unit, p, (ta_visitor_code){code, reducer})) return false;
    }
    /* Each register bytecode call of a visitor names the definition its WebAssembly twin now names. */
    for (ta_bc_call_site *site = p->bc_calls; site; site = site->previous) {
        if (site->function < TA_CALL_VISITOR || site->function == UINT32_MAX) continue;
        uint32_t entry = 0;
        while (entry < count && entries[entry].key != site->function) ++entry;
        site->function = entry < count ? entries[entry].index : UINT32_MAX - 1u;
    }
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
        if (!ta_compile_visitor(unit, p, (ta_visitor_code){visitor, 0})) return false;
        if (p->function_count != p->array_visitor) return false;
        for (unsigned k = 0; p->extended_visitors && k < TA_LOWERED_COUNT; ++k) {
            if (!ta_lowered_visitors[k].wide) continue;
            p->functions[p->function_count] = (ta_function){0};
            const char *body = ta_lowered_named(p, ta_lowered_visitors[k].member) ? ta_lowered_visitors[k].source : ta_lowered_visitors[k].stub;
            if (!ta_compile_visitor(unit, p, (ta_visitor_code){body, 0})) return false;
        }
    }
    return true;
}
