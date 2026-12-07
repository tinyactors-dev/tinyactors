/* Generated protocol drivers: dispatch, search, descriptor, own-value, iterable, coercion and
 * visitor functions emitted as WASM. */
#include "lower-tree.h"

/* The search protocol and the RegExp methods that run a pattern's automaton, before the dispatch
 * driver's generic call: a tree of their own, built here because they depend on the program's
 * patterns (d-dispatch-hook). This code executes inside the guest dispatcher. Ordinary GetMethod
 * and a user-defined @@search can suspend or throw through the same guest frames as a normal
 * method call. Native execution never calls back into the VM. */
typedef struct {
    ta_ir *ir;
    ta_place *reader;
    ta_body *body;
} ta_search_tree;

static uint32_t ta_search_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

static uint32_t ta_search_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

static uint32_t ta_search_local(ta_ir *ir, uint32_t slot, uint8_t type)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = type});
}

static uint32_t ta_search_binary(ta_ir *ir, uint8_t opcode, const uint32_t operands[2])
{
    uint8_t type = opcode == TA_OP_I64_OR ? TA_DYNAMIC : TA_BOOLEAN;
    return ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = opcode, .type = type, .left = operands[0], .right = operands[1]});
}

static uint32_t ta_search_not(ta_ir *ir, uint32_t operand)
{
    return ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = operand});
}

static uint32_t ta_search_native(ta_ir *ir, unsigned id)
{
    return ta_ir_value_is_native(ir, (ta_ir_value_is_native_parameters){.id = (int32_t)id});
}

static uint32_t ta_search_nullish(ta_ir *ir, uint32_t slot)
{
    return ta_ir_nullish_local(ir, (ta_ir_nullish_local_parameters){.slot = slot});
}

static uint32_t ta_search_type(ta_ir *ir, uint32_t slot, unsigned type)
{
    return ta_ir_type_is(ir, (ta_ir_type_is_parameters){.slot = slot, .name = TA_NAME_REFERENCE + (int32_t)type});
}

/* Whether the local holds neither an object nor a function (typeof's "object" includes null). */
static uint32_t ta_search_not_object(ta_ir *ir, uint32_t slot)
{
    return ta_search_not(ir, ta_search_binary(ir, TA_OP_I32_OR, (uint32_t[]){ta_search_type(ir, slot, TA_NAME_OBJECT),
        ta_search_type(ir, slot, TA_NAME_FUNCTION)}));
}

/* The steps when the condition holds. */
static uint32_t ta_search_when(ta_ir *ir, uint32_t condition, ta_ir_children steps)
{
    return ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = steps})});
}

static uint32_t ta_search_return(ta_ir *ir, uint32_t value)
{
    return ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_box(ir, value, 0)});
}

/* A TypeError with the message, thrown when the condition holds; 0 when the message is not interned. */
static uint32_t ta_search_refuse(const ta_search_tree *tree, uint32_t condition, const char *message)
{
    uint32_t offset;
    if (!ta_intern_string((ta_emitter){tree->reader, tree->body}, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD,
            .text = ta_text(message)}}, &offset)) return 0;
    tree->body->program->exception_tag = true;
    uint32_t thrown = ta_ir_throw_error(tree->ir, (ta_ir_throw_error_parameters){.kind = TA_ERROR_TYPEERROR, .message = (int32_t)offset});
    return ta_search_when(tree->ir, condition, (ta_ir_children){&thrown, 1});
}

/* ToString's TypeError for a Symbol in the local (7.1.17), before TA_INTRINSIC_VALUE_TO_STRING, which
 * converts one as String(value) does. */
static uint32_t ta_search_refuse_symbol(const ta_search_tree *tree, uint32_t slot)
{
    return ta_search_refuse(tree, ta_search_type(tree->ir, slot, TA_NAME_SYMBOL), "Cannot convert a Symbol to a string");
}

static uint32_t ta_search_get(ta_ir *ir, uint32_t receiver, uint32_t field)
{
    return ta_ir_protocol_read(ir, (ta_ir_protocol_read_parameters){.receiver = receiver, .kind = TA_STRING, .key = (int32_t)field});
}

static uint32_t ta_search_to_string(ta_ir *ir, uint32_t slot)
{
    uint32_t value = ta_search_local(ir, slot, TA_DYNAMIC);
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_TO_STRING, .type = TA_STRING,
        .arguments = {&value, 1}});
}

static uint32_t ta_search_dispatch(const ta_search_tree *tree, const ta_ir_dispatch_one_parameters *call)
{
    ta_ir_dispatch_one_parameters padded = *call;
    padded.padding = tree->body->program->arity - 1u;
    return ta_ir_dispatch_one(tree->ir, padded);
}

typedef struct { uint32_t key, previous; } ta_last_index;

/* Search restores lastIndex only if the property actually changed. The
 * shared SameValue implementation handles NaN, signed zero, and equal text
 * represented by different guest string handles. */
static uint32_t ta_search_restore_index(ta_ir *ir, ta_last_index index)
{
    uint32_t is = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_NATIVE_STATIC_OBJECT_IS, .type = TA_NATIVE});
    uint32_t same = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CALL_NATIVE_PAIR, .type = TA_DYNAMIC, .arguments = (ta_ir_children){(uint32_t[]){
        ta_search_undefined(ir), is, ta_search_get(ir, 0, index.key),
        ta_search_local(ir, index.previous, TA_DYNAMIC)}, 4}});
    uint32_t changed = ta_search_not(ir, ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_I32_WRAP_I64, .type = TA_BOOLEAN,
        .operand = same}));
    uint32_t key = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)index.key, .type = TA_STRING});
    uint32_t write = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .arguments = (ta_ir_children){(uint32_t[]){ta_search_local(ir, 0, TA_DYNAMIC), key, ta_search_local(ir, index.previous, TA_DYNAMIC)}, 3}})});
    uint32_t restore = ta_search_when(ir, changed, (ta_ir_children){&write, 1});
    return ta_search_when(ir, ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_SEARCH), (ta_ir_children){&restore, 1});
}

/* The automaton's words a RegExp descriptor gives, at the descriptor's address: its source, flags,
 * then the classes, transitions, accepting, width and end-only fields. */
static uint32_t ta_search_field(ta_ir *ir, uint32_t descriptor, uint32_t field)
{
    return ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_OP_I32_LOAD, .type = TA_BOOLEAN,
        .address = ta_search_binary(ir, TA_OP_I32_ADD, (uint32_t[]){ta_search_local(ir, descriptor, TA_BOOLEAN),
            ta_search_word(ir, (int32_t)((field + 2u) * 4u))})});
}

static uint32_t ta_search_byte(ta_ir *ir, const uint32_t address[2])
{
    return ta_ir_load(ir, (ta_ir_load_fields){.opcode = TA_OP_I32_LOAD8_U, .type = TA_BOOLEAN,
        .address = ta_search_binary(ir, TA_OP_I32_ADD, address)});
}

/* The leftmost match's start of the descriptor's automaton in the text, run from the end: a
 * number, -1 when nothing matches. Each acceptance is the start of a complete forward match; it is
 * kept, and the run goes on towards the beginning to find the leftmost one. Code units above byte
 * range share character class 128. */
static uint32_t ta_search_matcher(const ta_search_tree *tree, uint32_t text, uint32_t descriptor)
{
    ta_ir *ir = tree->ir;
    ta_arena *arena = tree->body->program->scratch;
    ta_function *function = tree->body->function;
    uint32_t position = ta_frame_local(arena, function, TA_BOOLEAN), state = ta_frame_local(arena, function, TA_BOOLEAN);
    uint32_t length = ta_frame_local(arena, function, TA_BOOLEAN), unit = ta_frame_local(arena, function, TA_BOOLEAN);
    uint32_t best = ta_frame_local(arena, function, TA_BOOLEAN);
    if (best == UINT32_MAX) return 0;
    uint32_t accepted = ta_search_byte(ir, (uint32_t[]){ta_search_field(ir, descriptor, 2), ta_search_local(ir, state, TA_BOOLEAN)});
    uint32_t at_end = ta_search_binary(ir, TA_OP_I32_OR, (uint32_t[]){ta_search_not(ir, ta_search_local(ir, position, TA_BOOLEAN)),
        ta_search_not(ir, ta_search_field(ir, descriptor, 4))});
    uint32_t kept = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = best, .variable = TA_BOOLEAN, .value = ta_search_local(ir, position, TA_BOOLEAN)});
    uint32_t code = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_CODE_UNIT, .type = TA_BOOLEAN, .arguments = (ta_ir_children){(uint32_t[]){
        ta_search_local(ir, text, TA_STRING), ta_search_local(ir, position, TA_BOOLEAN)}, 2}});
    uint32_t narrow = ta_search_binary(ir, TA_OP_I32_LT_U, (uint32_t[]){ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = unit,
        .variable = TA_BOOLEAN, .value = code}), ta_search_word(ir, 256)});
    uint32_t unit_value = ta_search_local(ir, unit, TA_BOOLEAN), wide = ta_search_word(ir, 128);
    uint32_t column = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_BOOLEAN, .condition = narrow,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&unit_value, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&wide, 1}})});
    uint32_t class = ta_search_byte(ir, (uint32_t[]){column, ta_search_field(ir, descriptor, 0)});
    uint32_t row = ta_search_binary(ir, TA_OP_I32_MUL, (uint32_t[]){ta_search_local(ir, state, TA_BOOLEAN), ta_search_field(ir, descriptor, 3)});
    uint32_t next = ta_search_byte(ir, (uint32_t[]){ta_search_binary(ir, TA_OP_I32_ADD, (uint32_t[]){row, class}),
        ta_search_field(ir, descriptor, 1)});
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t again = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t steps[] = {
        ta_search_when(ir, ta_search_binary(ir, TA_OP_I32_AND, (uint32_t[]){accepted, at_end}), (ta_ir_children){&kept, 1}),
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done, .condition = ta_search_not(ir, ta_search_local(ir, position, TA_BOOLEAN))}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = position, .variable = TA_BOOLEAN, .value = ta_search_binary(ir, TA_OP_I32_SUB, (uint32_t[]){ta_search_local(ir, position, TA_BOOLEAN),
            ta_search_word(ir, 1)})}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = state, .variable = TA_BOOLEAN, .value = next}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = again}),
    };
    ta_ir_attach_all(ir, again, (ta_ir_children){steps, sizeof steps / sizeof steps[0]});
    ta_ir_attach(ir, done, again);
    uint32_t text_length = ta_search_local(ir, text, TA_STRING);
    uint32_t run[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = length, .variable = TA_BOOLEAN, .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_LENGTH, .type = TA_BOOLEAN, .arguments = (ta_ir_children){&text_length, 1}})}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = best, .variable = TA_BOOLEAN, .value = ta_search_word(ir, -1)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = position, .variable = TA_BOOLEAN, .value = ta_search_local(ir, length, TA_BOOLEAN)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = state, .variable = TA_BOOLEAN, .value = ta_search_word(ir, 0)}),
        done,
        ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_OP_F64_CONVERT_I32_S, .type = TA_NUMBER, .operand = ta_search_local(ir, best, TA_BOOLEAN)}),
    };
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {run, sizeof run / sizeof run[0]}});
}

/* RegExp.prototype[@@search] and test on a RegExp receiver: RegExpExec, a callable exec run, else
 * the built-in one (22.2.7.1). The built-in exec on a RegExp whose descriptor has a DFA runs the
 * DFA; every other exec is dispatched. */
static uint32_t ta_search_regexp_methods(const ta_search_tree *tree)
{
    ta_ir *ir = tree->ir;
    ta_body *body = tree->body;
    ta_arena *arena = body->program->scratch;
    uint32_t text = ta_frame_local(arena, body->function, TA_STRING), method = ta_frame_local(arena, body->function, TA_DYNAMIC);
    uint32_t result = ta_frame_local(arena, body->function, TA_DYNAMIC), previous = ta_frame_local(arena, body->function, TA_DYNAMIC);
    uint32_t descriptor = ta_frame_local(arena, body->function, TA_BOOLEAN), answer = ta_frame_local(arena, body->function, TA_NUMBER);
    uint32_t index_key, exec_key, last_key;
    ta_emitter at = {tree->reader, body};
    if (answer == UINT32_MAX ||
        !ta_intern_string(at, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("index")}}, &index_key) ||
        !ta_intern_string(at, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("exec")}}, &exec_key) ||
        !ta_intern_string(at, (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = ta_text("lastIndex")}}, &last_key)) return 0;
    uint64_t native_exec = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_EXEC;
    /* lastIndex is read, and set to 0 when it is not, before a search. */
    uint32_t last = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)last_key, .type = TA_STRING});
    uint32_t reset = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_WRITE, .type = TA_DYNAMIC, .arguments = (ta_ir_children){(uint32_t[]){ta_search_local(ir, 0, TA_DYNAMIC), last, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 0, .type = TA_DYNAMIC})}, 3}})});
    uint32_t read_last = ta_search_binary(ir, TA_OP_I64_NE, (uint32_t[]){ta_ir_local_tee(ir, (ta_ir_local_tee_fields){.local = previous,
        .variable = TA_DYNAMIC, .value = ta_search_get(ir, 0, last_key)}), ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 0, .type = TA_DYNAMIC})});
    uint32_t search_reset = ta_search_when(ir, read_last, (ta_ir_children){&reset, 1});
    /* The DFA when the method is the built-in exec and the RegExp has one; the dispatch otherwise. */
    uint32_t dfa = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t dispatched = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t this_value = ta_search_local(ir, 0, TA_DYNAMIC);
    uint32_t has_automaton[2] = {
        ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = dispatched, .condition = ta_search_not(ir, ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
            .local = descriptor, .variable = TA_BOOLEAN, .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REGEXP_DESCRIPTOR, .type = TA_BOOLEAN, .arguments = (ta_ir_children){&this_value, 1}})}))}),
        ta_ir_br(ir, (ta_ir_br_fields){.label = dfa}),
    };
    uint32_t is_builtin = ta_search_binary(ir, TA_OP_I64_EQ, (uint32_t[]){ta_search_local(ir, method, TA_DYNAMIC),
        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = native_exec, .type = TA_DYNAMIC})});
    ta_ir_attach(ir, dispatched, ta_search_when(ir, is_builtin, (ta_ir_children){has_automaton, 2}));
    uint32_t matched = ta_search_not(ir, ta_search_nullish(ir, result));
    uint32_t exec_steps[] = {
        dispatched,
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = result, .variable = TA_DYNAMIC, .value = ta_search_dispatch(tree, &(ta_ir_dispatch_one_parameters){.receiver = 0, .method = method,
            .argument = text, .type = TA_STRING})}),
        ta_search_refuse(tree, ta_search_not_object(ir, result), "RegExp exec must return an object or null"),
        ta_search_restore_index(ir, (ta_last_index){last_key, previous}),
        ta_search_when(ir, ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_TEST), (ta_ir_children){(uint32_t[]){ta_search_return(ir, matched)}, 1}),
        ta_search_when(ir, ta_search_nullish(ir, result), (ta_ir_children){(uint32_t[]){
            ta_search_return(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = -1}))}, 1}),
        ta_search_return(ir, ta_search_get(ir, result, index_key)),
    };
    ta_ir_attach_all(ir, dfa, (ta_ir_children){exec_steps, sizeof exec_steps / sizeof exec_steps[0]});
    uint32_t found = ta_search_binary(ir, TA_OP_F64_GE, (uint32_t[]){ta_search_local(ir, answer, TA_NUMBER),
        ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0})});
    uint32_t matcher = ta_search_matcher(tree, text, descriptor);
    uint32_t steps[] = {
        ta_search_refuse(tree, ta_search_binary(ir, TA_OP_I32_OR, (uint32_t[]){ta_search_not_object(ir, 0), ta_search_nullish(ir, 0)}),
            "RegExp method requires an object"),
        ta_search_refuse_symbol(tree, 2),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = text, .variable = TA_STRING, .value = ta_search_to_string(ir, 2)}),
        ta_search_when(ir, ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_SEARCH), (ta_ir_children){&search_reset, 1}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = method, .variable = TA_DYNAMIC, .value = ta_search_get(ir, 0, exec_key)}),
        ta_search_when(ir, ta_search_not(ir, ta_search_type(ir, method, TA_NAME_FUNCTION)), (ta_ir_children){(uint32_t[]){
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = method, .variable = TA_DYNAMIC, .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = native_exec, .type = TA_DYNAMIC})})}, 1}),
        dfa,
        matcher == 0 ? 0 : ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = answer, .variable = TA_NUMBER, .value = matcher}),
        ta_search_restore_index(ir, (ta_last_index){last_key, previous}),
        ta_search_when(ir, ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_TEST), (ta_ir_children){(uint32_t[]){
            ta_search_return(ir, found)}, 1}),
        ta_search_return(ir, ta_search_local(ir, answer, TA_NUMBER)),
    };
    for (uint32_t i = 0; i < sizeof steps / sizeof steps[0]; ++i)
        if (steps[i] == 0) return 0;
    uint32_t regexp = ta_search_binary(ir, TA_OP_I32_OR, (uint32_t[]){ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_SEARCH),
        ta_search_native(ir, TA_NATIVE_PROTO_REGEXP_TEST)});
    return ta_search_when(ir, regexp, (ta_ir_children){steps, sizeof steps / sizeof steps[0]});
}

/* String.prototype.search (22.1.3.22): a receiver's own @@search, else the pattern's: an argument's
 * spelling that a pattern of the program spells, or a pattern compiled when the program runs. */
static uint32_t ta_search_string(const ta_search_tree *tree)
{
    ta_ir *ir = tree->ir;
    ta_program *p = tree->body->program;
    ta_arena *arena = p->scratch;
    ta_function *function = tree->body->function;
    uint32_t method = ta_frame_local(arena, function, TA_DYNAMIC), text = ta_frame_local(arena, function, TA_STRING);
    uint32_t descriptor = ta_frame_local(arena, function, TA_BOOLEAN);
    uint32_t source = ta_frame_local(arena, function, TA_STRING), pattern = ta_frame_local(arena, function, TA_DYNAMIC);
    ta_compiled_pattern *empty = ta_pattern_at(p, (ta_regex_request){.pattern = ta_text("")});
    if (pattern == UINT32_MAX || empty == NULL) return 0;
    uint32_t own = ta_search_when(ir, ta_search_not(ir, ta_search_nullish(ir, method)), (ta_ir_children){(uint32_t[]){
        ta_search_return(ir, ta_search_dispatch(tree, &(ta_ir_dispatch_one_parameters){.receiver = 2, .method = method,
            .argument = 0, .type = TA_DYNAMIC}))}, 1});
    uint32_t searcher[2] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = method, .variable = TA_DYNAMIC, .value = ta_ir_search_method(ir, (ta_ir_search_method_parameters){.pattern = 2})}), own};
    uint32_t spelled = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)empty->spelling, .type = TA_STRING});
    uint32_t converted = ta_search_to_string(ir, 2);
    uint32_t spelling = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_STRING,
        .condition = ta_search_binary(ir, TA_OP_I64_EQ, (uint32_t[]){ta_search_local(ir, 2, TA_DYNAMIC), ta_search_undefined(ir)}),
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&spelled, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&converted, 1}})});
    uint32_t known = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    for (ta_compiled_pattern *item = p->patterns; item; item = item->next) {
        if (!item->string_argument) continue;
        uint32_t item_spelling = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)item->spelling, .type = TA_STRING});
        ta_ir_attach(ir, known, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = descriptor, .variable = TA_BOOLEAN, .value = ta_search_word(ir, (int32_t)item->descriptor)}));
        ta_ir_attach(ir, known, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = known, .condition = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_STRING_EQUAL, .type = TA_BOOLEAN, .arguments = (ta_ir_children){(uint32_t[]){item_spelling, ta_search_local(ir, source, TA_STRING)}, 2}})}));
    }
    uint32_t source_value = ta_search_local(ir, source, TA_STRING), descriptor_value = ta_search_local(ir, descriptor, TA_BOOLEAN);
    ta_ir_attach(ir, known, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = descriptor, .variable = TA_BOOLEAN, .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REGEXP_UNCOMPILED, .type = TA_BOOLEAN, .arguments = (ta_ir_children){&source_value, 1}})}));
    uint32_t steps[] = {
        ta_search_refuse(tree, ta_search_nullish(ir, 0), "String.search requires a receiver"),
        /* Only an object's @@search is read (22.1.3.22 step 2): a primitive pattern's prototype is not. */
        ta_search_when(ir, ta_search_binary(ir, TA_OP_I32_AND, (uint32_t[]){ta_search_not(ir, ta_search_nullish(ir, 2)),
            ta_search_not(ir, ta_search_not_object(ir, 2))}), (ta_ir_children){searcher, 2}),
        ta_search_refuse_symbol(tree, 0),
        ta_search_refuse_symbol(tree, 2),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = text, .variable = TA_STRING, .value = ta_search_to_string(ir, 0)}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = source, .variable = TA_STRING, .value = spelling}),
        known,
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = pattern, .variable = TA_DYNAMIC, .value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_REGEXP_NEW, .type = TA_RECORD, .arguments = (ta_ir_children){&descriptor_value, 1}})}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = method, .variable = TA_DYNAMIC, .value = ta_ir_search_method(ir, (ta_ir_search_method_parameters){.pattern = pattern})}),
        ta_search_return(ir, ta_search_dispatch(tree, &(ta_ir_dispatch_one_parameters){.receiver = pattern, .method = method,
            .argument = text, .type = TA_STRING})),
    };
    for (uint32_t i = 0; i < sizeof steps / sizeof steps[0]; ++i)
        if (steps[i] == 0) return 0;
    return ta_search_when(ir, ta_search_native(ir, TA_NATIVE_PROTO_STRING_SEARCH), (ta_ir_children){steps, sizeof steps / sizeof steps[0]});
}

/* Writes the search protocol into the dispatch as a tree of its own, appended to its bytecode. */
static bool ta_emit_search_protocol(ta_compilation *compilation, ta_body *body)
{
    ta_place reader = {compilation, body->program->sources[0], 0, 0};
    ta_ir tree_ir;
    ta_ir *ir = &tree_ir;
    ta_ir_begin(ir, body->program->scratch);
    ir->result = TA_DYNAMIC;
    ta_search_tree tree = {ir, &reader, body};
    uint32_t search = ta_search_string(&tree), methods = search ? ta_search_regexp_methods(&tree) : 0;
    uint32_t root = methods ? ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){search, methods}, 2}}) : 0;
    bool written = root != 0 && !ir->failed && ta_ir_represent(ir) && ta_ir_emit(ir, body, root);
    (void)ta_ir_emit_bc(ir, body, written ? root : 0);
    ta_ir_end(ir);
    return written && !body->writer.failed;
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
    /* The search protocol is a tree before the driver's: it depends on the program's patterns
     * (d-dispatch-hook). The two are one function's bytecode. */
    if (program->regex_objects && !ta_bc_series_open(&body, &compilation->arena)) return false;
    if ((program->regex_objects && !ta_emit_search_protocol(compilation, &body)) ||
        !ta_driver_dispatch_body(&body, (ta_driver_dispatch_parameters){
            .width = program->arity + 3u, .arity = program->arity, .window = program->arity + 1u, .count = program->arity + 2u, .table = table}))
        return false;
    ta_write_byte(&body.writer, TA_OP_END);
    dispatch->code = (ta_bytes){program->code.data + start, program->code.length - start};
    if (program->regex_objects) (void)ta_bc_series_close(&body);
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
    /* An array callback method's name asks a linked image for the visitors (ta_note_visitors). */
    ta_library_text(units, "return [x.forEach,");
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
