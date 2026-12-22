/* The machine assembler, conversions, independent verifier, optimizer and selected-target pipeline.
 * A local encoding oracle also checks WebAssembly bytes, import order, direct call references and
 * throw-site marks, without keeping the retired byte-writing compiler helpers in production. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir.h"

enum { TA_TEST_CODE = 4096, TA_TEST_SCRATCH = 1 << 18, TA_TEST_SITE = 5, TA_TEST_TEXT = 4096 };

/* The place of every body's throw sites: source 0. An IR node's site is one past its byte offset,
 * so a node at TA_TEST_SITE marks byte TA_TEST_SITE - 1. */
static const ta_place ta_test_place = {.source_index = 0};

/* One body with what it writes to: code and the program's scratch arena. */
typedef struct {
    ta_program program;
    ta_body body;
    ta_buffer code;
    ta_arena arena;
    uint8_t code_bytes[TA_TEST_CODE];
    uint8_t scratch[TA_TEST_SCRATCH];
} ta_test_side;

typedef struct {
    ta_test_side hand, tree;
    ta_ir ir;
    ta_function function; /* The optimizer's function, for the tests of a whole body. */
} ta_test_pair;

static void ta_test_reset(ta_test_side *side)
{
    memset(side, 0, sizeof *side);
    side->arena = (ta_arena){side->scratch, sizeof side->scratch, 0, NULL};
    side->code = (ta_buffer){side->code_bytes, sizeof side->code_bytes, 0};
    side->program.scratch = &side->arena;
    side->program.arity = 3;
    side->body.program = &side->program;
    side->body.place = &ta_test_place;
    side->body.writer = (ta_writer){&side->code, false};
}

static void ta_test_begin(ta_test_pair *pair)
{
    ta_test_reset(&pair->hand);
    ta_test_reset(&pair->tree);
    ta_ir_begin(&pair->ir, &pair->tree.arena);
}

static void ta_test_dump(const char *label, const ta_buffer *code)
{
    fprintf(stderr, "  %s:", label);
    for (size_t i = 0; i < code->length; ++i) fprintf(stderr, " %02x", code->data[i]);
    fprintf(stderr, "\n");
}

/* The call sites and marks of a side, as offsets into its code, newest first. */
static size_t ta_test_calls(const ta_test_side *side, uint64_t *out)
{
    size_t count = 0;
    for (const ta_call_site *call = side->program.calls; call && count < 64; call = call->previous)
        out[count++] = ((uint64_t)(call->operand - side->code.data) << 32) | call->function;
    return count;
}

static size_t ta_test_marks(const ta_test_side *side, uint64_t *out)
{
    size_t count = 0;
    for (const ta_position_site *site = side->program.positions; site && count < 64; site = site->previous)
        out[count++] = ((uint64_t)(site->at - side->code.data) << 32) | site->offset;
    return count;
}

static bool ta_test_lists(const char *name, const ta_test_pair *pair, size_t (*list)(const ta_test_side *, uint64_t *))
{
    uint64_t hand[64], tree[64];
    size_t hand_count = list(&pair->hand, hand), tree_count = list(&pair->tree, tree);
    if (hand_count == tree_count && memcmp(hand, tree, hand_count * sizeof hand[0]) == 0) return true;
    fprintf(stderr, "ir-test: %s: %s differ (%zu, %zu)\n", name, list == ta_test_calls ? "call sites" : "marks",
            hand_count, tree_count);
    return false;
}

/* Emits the tree's root, ends the IR, and compares both sides. */
static bool ta_test_same(const char *name, ta_test_pair *pair, uint32_t root)
{
    bool emitted = ta_ir_emit(&pair->ir, &pair->tree.body, root);
    ta_ir_end(&pair->ir);
    const ta_buffer *hand = &pair->hand.code, *tree = &pair->tree.code;
    if (!emitted || pair->hand.body.writer.failed) {
        fprintf(stderr, "ir-test: %s: %s\n", name, emitted ? "the code helpers failed" : "the emitter failed");
        return false;
    }
    if (hand->length != tree->length || memcmp(hand->data, tree->data, hand->length) != 0) {
        fprintf(stderr, "ir-test: %s: the bytes differ\n", name);
        ta_test_dump("code helpers", hand);
        ta_test_dump("IR", tree);
        return false;
    }
    if (pair->hand.program.intrinsic_count != pair->tree.program.intrinsic_count ||
        memcmp(pair->hand.program.intrinsics, pair->tree.program.intrinsics,
               pair->hand.program.intrinsic_count * sizeof pair->hand.program.intrinsics[0]) != 0) {
        fprintf(stderr, "ir-test: %s: the intrinsics differ\n", name);
        return false;
    }
    if (pair->tree.arena.capacity != sizeof pair->tree.scratch) {
        fprintf(stderr, "ir-test: %s: the IR kept %zu bytes of the arena\n", name,
                sizeof pair->tree.scratch - pair->tree.arena.capacity);
        return false;
    }
    return ta_test_lists(name, pair, ta_test_calls) && ta_test_lists(name, pair, ta_test_marks);
}

static uint32_t ta_test_local(ta_ir *ir, uint32_t local, uint8_t type)
{
    return ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = local, .type = type});
}

/* An independent encoding oracle, not an alternate path through the compiler. */
static void ta_test_box_value(ta_body *body, uint8_t type)
{
    if (type == TA_DYNAMIC) return;
    if (type == TA_NUMBER) {
        ta_intrinsic_call(body, TA_INTRINSIC_VALUE_NUMBER);
        return;
    }
    ta_writer *writer = &body->writer;
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(type));
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_OR);
}

static void ta_test_open_label(ta_body *body, uint8_t opcode)
{
    ta_write_byte(&body->writer, opcode);
    ta_write_byte(&body->writer, TA_VOID);
}

static void ta_test_close_label(ta_body *body)
{
    ta_write_byte(&body->writer, TA_OP_END);
}

/* Boxing for each representation a value boxes from. */
static bool ta_test_box(ta_test_pair *pair)
{
    static const uint8_t types[] = {TA_NUMBER, TA_BOOLEAN, TA_STRING, TA_NULL, TA_SYMBOL, TA_RECORD, TA_VOID, TA_DYNAMIC};
    bool passed = true;
    for (size_t i = 0; i < sizeof types; ++i) {
        ta_test_begin(pair);
        ta_body *body = &pair->hand.body;
        if (types[i] != TA_VOID) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, 3);
        if (types[i] == TA_NUMBER) ta_mark_token(body, TA_TEST_SITE - 1); /* a number boxes by a call */
        ta_test_box_value(body, types[i]);
        ta_ir *ir = &pair->ir;
        uint32_t value = types[i] == TA_VOID ? ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID})
                                             : ta_test_local(ir, 3, types[i]);
        char name[32];
        snprintf(name, sizeof name, "box %s", ta_ir_type_names[types[i]]);
        passed &= ta_test_same(name, pair, ta_ir_box(ir, value, TA_TEST_SITE));
    }
    return passed;
}

/* A direct call and a throw: their call sites and marks where the IR puts them. */
static bool ta_test_calls_and_throws(ta_test_pair *pair)
{
    bool passed = true;
    ta_test_begin(pair);
    ta_index_instruction(&pair->hand.body.writer, TA_OP_LOCAL_GET, 0);
    ta_mark_token(&pair->hand.body, TA_TEST_SITE - 1); /* the truth's mark, at the same byte, is not kept */
    (void)ta_definition_call(&pair->hand.body, 5);
    ta_intrinsic_call(&pair->hand.body, TA_INTRINSIC_VALUE_TRUTH);
    ta_ir *ir = &pair->ir;
    uint32_t argument = ta_test_local(ir, 0, TA_DYNAMIC);
    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = 5, .type = TA_DYNAMIC, .site = TA_TEST_SITE, .arguments = {&argument, 1}});
    uint32_t truth = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_VALUE_TRUTH, .type = TA_BOOLEAN, .site = TA_TEST_SITE, .arguments = {&call, 1}});
    passed &= ta_ir_represent(ir) && ta_test_same("call_definition", pair, truth);

    ta_test_begin(pair);
    ta_writer *writer = &pair->hand.body.writer;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_mark_token(&pair->hand.body, 8);
    ta_index_instruction(writer, TA_OP_THROW, 0);
    uint32_t thrown = ta_test_local(&pair->ir, 0, TA_DYNAMIC);
    uint32_t root = ta_ir_throw(&pair->ir, (ta_ir_throw_fields){.tag = 0, .site = 9, .values = {&thrown, 1}});
    passed &= ta_ir_represent(&pair->ir) && ta_test_same("throw", pair, root);
    return passed;
}

/* Labels by reference: nested blocks, a loop, an if and a try_table. Only the WebAssembly backend
 * counts branch depths. A label's node is made first, so the branches inside can name it. */
static uint32_t ta_test_control_tree(ta_ir *ir)
{
    uint32_t outer = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    ta_ir_attach(ir, outer, loop);
    ta_ir_attach(ir, loop, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = outer, .condition = ta_test_local(ir, 0, TA_BOOLEAN)}));
    uint32_t branch = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_test_local(ir, 1, TA_BOOLEAN)});
    uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){.site = 0});
    uint32_t otherwise = ta_ir_else(ir, (ta_ir_else_fields){.site = 0});
    ta_ir_attach(ir, branch, then);
    ta_ir_attach(ir, branch, otherwise);
    ta_ir_attach(ir, then, ta_ir_br(ir, (ta_ir_br_fields){.label = loop}));
    ta_ir_attach(ir, otherwise, ta_ir_br(ir, (ta_ir_br_fields){.label = branch}));
    ta_ir_attach(ir, loop, branch);
    /* A try_table whose catch leaves to a block of the caught value, inside a block it skips to. */
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    uint32_t region = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID});
    ta_ir_attach(ir, done, caught);
    ta_ir_attach(ir, caught, region);
    ta_ir_attach(ir, region, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
    ta_ir_attach(ir, caught, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
    ta_ir_attach(ir, outer, done);
    return outer;
}

static bool ta_test_control(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_body *body = &pair->hand.body;
    ta_writer *writer = &body->writer;
    ta_test_open_label(body, TA_OP_BLOCK);
    ta_test_open_label(body, TA_OP_LOOP);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_index_instruction(writer, TA_OP_BR_IF, 1);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 1);
    ta_test_open_label(body, TA_OP_IF);
    ta_index_instruction(writer, TA_OP_BR, 1);
    ta_write_byte(writer, TA_OP_ELSE);
    ta_index_instruction(writer, TA_OP_BR, 0);
    ta_test_close_label(body);
    ta_test_close_label(body);
    ta_test_open_label(body, TA_OP_BLOCK);
    ta_write_byte(writer, TA_OP_BLOCK);
    ta_write_byte(writer, TA_I64);
    ta_test_open_label(body, TA_OP_TRY_TABLE);
    ta_write_byte(writer, 1);
    ta_write_byte(writer, 0); /* catch */
    ta_write_byte(writer, 0); /* the tag */
    ta_write_byte(writer, 0); /* to the i64 block, counted outside the try_table */
    ta_index_instruction(writer, TA_OP_BR, 2);
    ta_test_close_label(body);
    ta_index_instruction(writer, TA_OP_BR, 1);
    ta_write_byte(writer, TA_OP_END);
    ta_write_byte(writer, TA_OP_DROP);
    ta_test_close_label(body);
    ta_test_close_label(body);
    uint32_t root = ta_test_control_tree(&pair->ir);
    /* The i64 block is a statement of the outer block's body: the pass drops its value. */
    return ta_ir_represent(&pair->ir) && ta_test_same("labels", pair, root);
}

static bool ta_test_text(const char *name, const char *text, const char *expected)
{
    if (strcmp(text, expected) == 0) return true;
    fprintf(stderr, "ir-test: %s:\n%s\nexpected:\n%s\n", name, text, expected);
    return false;
}

/* The printer: a node a line, its operands, its type; a label as its depth. */
static bool ta_test_printer(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t root = ta_test_control_tree(ir);
    uint32_t search = ta_ir_search_method(ir, (ta_ir_search_method_parameters){.pattern = 2});
    bool represented = ta_ir_represent(ir);
    char text[TA_TEST_TEXT] = {0};
    ta_buffer buffer = {(uint8_t *)text, sizeof text - 1, 0};
    ta_writer writer = {&buffer, false};
    ta_ir_print(ir, root, &writer);
    ta_ir_print(ir, search, &writer);
    ta_ir_end(ir);
    return represented && !writer.failed && ta_test_text("printer", text,
        "block : void\n"
        "  loop : void\n"
        "    br_if 1 : void\n"
        "      local.get 0 : boolean\n"
        "    if : void\n"
        "      local.get 1 : boolean\n"
        "      then : void\n"
        "        br 2 : never\n"
        "      else : void\n"
        "        br 6 : never\n"
        "  block : void\n"
        "    drop : void\n"
        "      block : dynamic\n"
        "        try_table 0 12 : void\n"
        "          br 11 : never\n"
        "        br 11 : never\n"
        "call property_read : dynamic\n"
        "  local.get 2 : dynamic\n"
        "  binary i64.or : dynamic\n"
        "    unary i64.extend_i32_u : dynamic\n"
        "      i32.const -8 : symbol\n"
        "    i64.const 0xfff9000a00000000 : dynamic\n");
}

/* The representation pass: unboxing where a number or a word is wanted from a tagged value,
 * dropping a statement's value, and refusing what no conversion makes. */
static bool ta_test_representation(ta_test_pair *pair)
{
    bool passed = true;
    ta_test_begin(pair);
    ta_writer *writer = &pair->hand.body.writer;
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_write_byte(writer, TA_OP_F64_REINTERPRET_I64);
    ta_write_byte(writer, TA_OP_F64_CONST);
    ta_write_double(writer, 1);
    ta_write_byte(writer, TA_OP_F64_ADD);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, 4);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 0);
    ta_write_byte(writer, TA_OP_I32_WRAP_I64);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, 5);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, 4);
    ta_intrinsic_call(&pair->hand.body, TA_INTRINSIC_VALUE_NUMBER); /* a conversion the pass inserts marks nothing */
    ta_write_byte(writer, TA_OP_RETURN);
    ta_ir *ir = &pair->ir;
    ir->result = TA_DYNAMIC;
    uint32_t sum = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_F64_ADD, .left = ta_test_local(ir, 0, TA_DYNAMIC),
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1})});
    uint32_t statements[] = {
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_NUMBER, .value = sum}),
        ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 5, .variable = TA_STRING, .value = ta_test_local(ir, 0, TA_DYNAMIC)}),
        ta_ir_return(ir, (ta_ir_return_fields){.value = ta_test_local(ir, 4, TA_NUMBER)}),
    };
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {statements, 3}});
    passed &= ta_ir_represent(ir) && ta_test_same("unboxing", pair, root);

    /* A number where a branch's condition is wanted: no conversion makes one. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    ta_ir_attach(ir, loop, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = loop, .condition = ta_test_local(ir, 0, TA_NUMBER)}));
    if (ta_ir_represent(ir)) {
        fprintf(stderr, "ir-test: a number as a condition was converted\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* A branch to a block it is not inside: the emitter refuses it. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t elsewhere = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t block = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    ta_ir_attach(ir, block, ta_ir_br(ir, (ta_ir_br_fields){.label = elsewhere}));
    if (ta_ir_emit(ir, &pair->tree.body, block)) {
        fprintf(stderr, "ir-test: a branch to a block outside it was emitted\n");
        passed = false;
    }
    ta_ir_end(ir);
    return passed;
}

/* A tree deeper than any C stack would allow a recursive walk: the walks are loops. */
static bool ta_test_depth(ta_test_pair *pair)
{
    enum { TA_TEST_DEPTH = 1000 };
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t value = ta_test_local(ir, 0, TA_BOOLEAN);
    for (uint32_t i = 0; i < TA_TEST_DEPTH; ++i)
        value = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = value});
    bool emitted = ta_ir_represent(ir) && ta_ir_emit(ir, &pair->tree.body, value);
    ta_ir_end(ir);
    if (!emitted || pair->tree.code.length != 2 + TA_TEST_DEPTH) {
        fprintf(stderr, "ir-test: a deep tree was not emitted whole\n");
        return false;
    }
    return true;
}

/* Mid-level IR optimizer (src/ir-opt.c, build/ir-rewrite.inc): verifies constant box folding,
 * handle tag-pack folding, chained arithmetic folds, double-eqz cancellation, drop cleanup,
 * and dominated TDZ check elimination. */
static bool ta_test_optimize(ta_test_pair *pair)
{
    bool passed = true;

    /* Chained fold: f64.neg(f64.add(2.0, 3.0)) boxed via value_number -> single i64.const(-5.0). */
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t sum = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_F64_ADD,
        .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 2.0}),
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 3.0}),
    });
    uint32_t neg = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_NEG, .operand = sum});
    uint32_t root = ta_ir_box_number(ir, (ta_ir_box_number_parameters){.value = neg});
    if (!ta_ir_optimize(ir, &root) || ir->nodes[root].kind != TA_IR_I64_CONST ||
        ir->nodes[root].bits != ((ta_binary64){.number = -5.0}).bits) {
        fprintf(stderr, "ir-test: chained f64 constant box fold failed\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* Constant handle tag-pack folds 4 ops into one i64.const. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t handle = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 42, .type = TA_STRING});
    root = ta_ir_box_handle(ir, (ta_ir_box_handle_parameters){.value = handle, .kind = TA_STRING});
    if (!ta_ir_optimize(ir, &root) || ir->nodes[root].kind != TA_IR_I64_CONST ||
        ir->nodes[root].bits != (ta_tag_prefix(TA_STRING) | UINT64_C(42))) {
        fprintf(stderr, "ir-test: constant handle pack fold failed\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* Double i32.eqz cancels on a comparison (0/1) but stays on an arbitrary i32 local. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t cmp = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_I32_EQ,
        .left = ta_test_local(ir, 0, TA_BOOLEAN),
        .right = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN}),
    });
    uint32_t e1 = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = cmp});
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = e1});
    if (!ta_ir_optimize(ir, &root) || root != cmp) {
        fprintf(stderr, "ir-test: double eqz cancellation on comparison failed\n");
        passed = false;
    }
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t raw = ta_test_local(ir, 0, TA_BOOLEAN);
    uint32_t r1 = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = raw});
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = r1});
    if (!ta_ir_optimize(ir, &root) || root == raw) {
        fprintf(stderr, "ir-test: double eqz wrongly cancelled non-0/1 local\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* Dominated duplicate module_initialized check is removed; first stays. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t flag1 = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = 3, .type = TA_BOOLEAN});
    uint32_t check1 = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_MODULE_INITIALIZED, .type = TA_VOID, .arguments = {&flag1, 1}});
    uint32_t flag2 = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = 3, .type = TA_BOOLEAN});
    uint32_t check2 = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_MODULE_INITIALIZED, .type = TA_VOID, .arguments = {&flag2, 1}});
    uint32_t steps[] = {check1, check2};
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, 2}});
    if (!ta_ir_optimize(ir, &root) || ir->nodes[root].first != check1 ||
        ir->nodes[ir->nodes[check1].next].kind != TA_IR_SEQUENCE) {
        fprintf(stderr, "ir-test: dominated module_initialized check was not eliminated\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* drop(local_tee(L, v)) -> local_set(L, v). */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t tee = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
        .local = 2, .variable = TA_NUMBER, .value = ta_test_local(ir, 0, TA_NUMBER)});
    root = ta_ir_drop(ir, (ta_ir_drop_fields){.value = tee});
    if (!ta_ir_optimize(ir, &root) || ir->nodes[root].kind != TA_IR_LOCAL_SET || ir->nodes[root].index != 2) {
        fprintf(stderr, "ir-test: drop(local_tee) rewrite failed\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* i32.eqz(i32.lt_s(a, b)) -> i32.ge_s(a, b); i32.eqz(f64.lt(a, b)) stays (NaN). */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t less = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_LT_S,
        .left = ta_test_local(ir, 0, TA_BOOLEAN), .right = ta_test_local(ir, 1, TA_BOOLEAN)});
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = less});
    if (!ta_ir_optimize(ir, &root) || root != less || ir->nodes[root].opcode != TA_IR_OP_I32_GE_S) {
        fprintf(stderr, "ir-test: eqz of an i32 ordering was not inverted\n");
        passed = false;
    }
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t below = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_LT,
        .left = ta_test_local(ir, 0, TA_NUMBER), .right = ta_test_local(ir, 1, TA_NUMBER)});
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .operand = below});
    if (!ta_ir_optimize(ir, &root) || root == below || ir->nodes[below].opcode != TA_IR_OP_F64_LT) {
        fprintf(stderr, "ir-test: eqz of an f64 ordering was wrongly inverted\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* f64.reinterpret_i64(i64.const) is the f64 of those bits. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint64_t pi = ((ta_binary64){.number = 3.25}).bits;
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_REINTERPRET_I64,
        .operand = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = pi, .type = TA_DYNAMIC})});
    if (!ta_ir_optimize(ir, &root) || ir->nodes[root].kind != TA_IR_F64_CONST || ir->nodes[root].bits != pi) {
        fprintf(stderr, "ir-test: reinterpret of a constant did not fold\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* x * 1 and x - 0 are x; x + 0 stays (x = -0 gives +0), 0 - x stays. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t x = ta_test_local(ir, 0, TA_NUMBER);
    uint32_t times = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_MUL,
        .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0}), .right = x});
    root = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_SUB, .left = times,
        .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0.0})});
    if (!ta_ir_optimize(ir, &root) || root != x) {
        fprintf(stderr, "ir-test: 1 * x - 0 did not fold to x\n");
        passed = false;
    }
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t plus = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
        .left = ta_test_local(ir, 0, TA_NUMBER), .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0.0})});
    uint32_t minus = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_SUB,
        .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0.0}), .right = plus});
    root = minus;
    if (!ta_ir_optimize(ir, &root) || root != minus || ir->nodes[minus].last != plus) {
        fprintf(stderr, "ir-test: x + 0 or 0 - x was wrongly folded\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* Dead stores, in a function's own tree: local 4 = 0 overwritten by local 4 = local 0 + 1 is gone,
     * and local 5 = call (never read) keeps its call; local 6 = 2 read by the return stays. */
    ta_test_begin(pair);
    ir = &pair->ir;
    ir->function = &pair->function;
    uint32_t zero = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_NUMBER,
        .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 0.0})});
    uint32_t again = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_NUMBER,
        .value = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .left = ta_test_local(ir, 0, TA_NUMBER),
            .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0})})});
    uint32_t effect = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NUMBER,
        .type = TA_DYNAMIC, .arguments = {(uint32_t[]){ta_test_local(ir, 0, TA_NUMBER)}, 1}});
    uint32_t unread = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 5, .variable = TA_DYNAMIC, .value = effect});
    uint32_t kept_set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 6, .variable = TA_NUMBER,
        .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 2.0})});
    uint32_t sum4 = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .left = ta_test_local(ir, 4, TA_NUMBER),
        .right = ta_test_local(ir, 6, TA_NUMBER)});
    uint32_t stores[] = {zero, again, unread, kept_set, sum4};
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {stores, 5}});
    if (!ta_ir_optimize(ir, &root)) {
        fprintf(stderr, "ir-test: dead stores failed\n");
        passed = false;
    } else {
        uint32_t sets4 = 0, drops = 0, calls = 0;
        for (uint32_t node = 1; node < ir->count; ++node) {
            if (ir->nodes[node].parent == 0 && node != root) continue;
            sets4 += ir->nodes[node].kind == TA_IR_LOCAL_SET && ir->nodes[node].index == 4;
            drops += ir->nodes[node].kind == TA_IR_DROP;
            calls += ir->nodes[node].kind == TA_IR_CALL_INTRINSIC;
        }
        if (sets4 != 1 || drops != 1 || calls != 1 || ir->nodes[again].parent == 0) {
            fprintf(stderr, "ir-test: dead stores kept %u stores of local 4, %u drops, %u calls\n", sets4, drops, calls);
            passed = false;
        }
    }
    ta_ir_end(ir);

    /* Loop rotation: block B { loop L { br_if B (eqz(local 0 < 10)); local 0 += 1; br L } } becomes
     * block B { if (local 0 < 10) { loop L { local 0 += 1; br_if L (local 0 < 10) } } }. A loop with
     * another branch to L (a continue that re-tests) stays. */
    for (uint32_t continued = 0; continued < 2; ++continued) {
        ta_test_begin(pair);
        ir = &pair->ir;
        uint32_t exit_block = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
        uint32_t cycle = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
        ta_ir_attach(ir, exit_block, cycle);
        uint32_t test = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = exit_block,
            .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ,
                .operand = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_LT, .left = ta_test_local(ir, 0, TA_NUMBER),
                    .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 10.0})})})});
        uint32_t step = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_NUMBER,
            .value = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD, .left = ta_test_local(ir, 0, TA_NUMBER),
                .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1.0})})});
        uint32_t retest = continued ? ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = cycle, .condition = ta_test_local(ir, 1, TA_BOOLEAN)}) : 0;
        ta_ir_attach(ir, cycle, test);
        ta_ir_attach(ir, cycle, step);
        ta_ir_attach(ir, cycle, retest);
        ta_ir_attach(ir, cycle, ta_ir_br(ir, (ta_ir_br_fields){.label = cycle}));
        root = exit_block;
        bool optimized = ta_ir_optimize(ir, &root);
        uint32_t branch = ir->nodes[exit_block].first, entry = ir->nodes[branch].first;
        uint32_t then = ir->nodes[entry].next, edge = ir->nodes[cycle].last;
        bool rotated = optimized && ir->nodes[branch].kind == TA_IR_IF && ir->nodes[entry].kind == TA_IR_BINARY &&
            ir->nodes[entry].opcode == TA_IR_OP_F64_LT && ir->nodes[then].kind == TA_IR_THEN && ir->nodes[then].first == cycle &&
            ir->nodes[cycle].first == step && ir->nodes[edge].kind == TA_IR_BR_IF && ir->nodes[edge].target == cycle &&
            ir->nodes[ir->nodes[edge].first].kind == TA_IR_BINARY && ir->nodes[ir->nodes[edge].first].opcode == TA_IR_OP_F64_LT;
        if (!optimized || rotated == (continued != 0) || (continued && ir->nodes[cycle].first != test)) {
            fprintf(stderr, "ir-test: loop rotation %s\n", continued ? "rotated a loop with a continue" : "failed");
            passed = false;
        }
        ta_ir_end(ir);
    }

    /* Shared boxes: property_read(box(local 0), box(local 0)) boxes once into a new temporary; after
     * local 0 = 5 the next box is a box again. */
    ta_test_begin(pair);
    ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 1, .local_count = 0};
    ir->function = &pair->function;
    uint32_t box1 = ta_ir_box(ir, ta_test_local(ir, 0, TA_NUMBER), 0);
    uint32_t box2 = ta_ir_box(ir, ta_test_local(ir, 0, TA_NUMBER), 0);
    uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
        .type = TA_DYNAMIC, .arguments = {(uint32_t[]){box1, box2}, 2}});
    uint32_t write = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_NUMBER,
        .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 5.0})});
    uint32_t box3 = ta_ir_box(ir, ta_test_local(ir, 0, TA_NUMBER), 0);
    uint32_t shared[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = read}), write, box3};
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {shared, 3}});
    ta_ir_share_boxes(ir, root);
    uint32_t first_argument = ir->nodes[read].first, second_argument = ir->nodes[first_argument].next;
    if (ir->failed || pair->function.local_count != 1 || ir->nodes[first_argument].kind != TA_IR_LOCAL_TEE ||
        ir->nodes[first_argument].index != 1 || ir->nodes[first_argument].first != box1 ||
        ir->nodes[second_argument].kind != TA_IR_LOCAL_GET || ir->nodes[second_argument].index != 1 ||
        ir->nodes[root].last != box3 || ir->nodes[box3].kind != TA_IR_CALL_INTRINSIC) {
        fprintf(stderr, "ir-test: shared boxes did not reuse the first box or reused it after a write\n");
        passed = false;
    }
    ta_ir_end(ir);

    /* Shared handle boxes: the same tag packed onto local 0 twice packs once, another tag packs
     * again, and the first pack still holds after an if that writes local 1 but not after one
     * that writes local 0. */
    for (uint32_t overwritten = 0; overwritten < 2; ++overwritten) {
        ta_test_begin(pair);
        ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 2, .local_count = 0};
        ir->function = &pair->function;
        uint32_t packs[4];
        for (uint32_t at = 0; at < 4; ++at)
            packs[at] = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_OR, .type = TA_DYNAMIC,
                .left = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I64_EXTEND_I32_U, .operand = ta_test_local(ir, 0, TA_ARRAY)}),
                .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = at == 2 ? 0xfff9000c00000000u : 0xfff9000b00000000u})});
        uint32_t packed = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROPERTY_READ,
            .type = TA_DYNAMIC, .arguments = {packs, 3}});
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = overwritten ? 0 : 1, .variable = TA_ARRAY,
            .value = ta_test_local(ir, 1, TA_ARRAY)});
        uint32_t branch = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = ta_test_local(ir, 1, TA_BOOLEAN), .consequent = store});
        uint32_t statements[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = packed}), branch, packs[3]};
        root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {statements, 3}});
        ta_ir_share_boxes(ir, root);
        uint32_t pack1 = ir->nodes[packed].first, pack2 = ir->nodes[pack1].next, pack3 = ir->nodes[pack2].next;
        uint32_t after = ir->nodes[root].last;
        bool reused = ir->nodes[after].kind == TA_IR_LOCAL_GET && ir->nodes[after].index == 2;
        if (ir->failed || pair->function.local_count != 1 || ir->nodes[pack1].kind != TA_IR_LOCAL_TEE ||
            ir->nodes[pack2].kind != TA_IR_LOCAL_GET || ir->nodes[pack2].index != 2 || pack3 != packs[2] ||
            reused == (overwritten != 0) || (overwritten && after != packs[3])) {
            fprintf(stderr, "ir-test: shared handle boxes did not pack once per tag and write\n");
            passed = false;
        }
        ta_ir_end(ir);
    }

    /* Constant propagation + constant if pruning: local 3 = 1; if (local 3) 7 else 9 -> 7. */
    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t set3 = ta_ir_local_set(ir, (ta_ir_local_set_fields){
        .local = 3, .variable = TA_BOOLEAN,
        .value = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN})});
    uint32_t then_n = ta_ir_then(ir, (ta_ir_then_fields){
        .body = {(uint32_t[]){ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 7.0})}, 1}});
    uint32_t else_n = ta_ir_else(ir, (ta_ir_else_fields){
        .body = {(uint32_t[]){ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 9.0})}, 1}});
    uint32_t branch = ta_ir_if(ir, (ta_ir_if_fields){
        .type = TA_NUMBER, .condition = ta_test_local(ir, 3, TA_BOOLEAN),
        .consequent = then_n, .alternative = else_n});
    uint32_t seq[] = {set3, branch};
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {seq, 2}});
    if (!ta_ir_optimize(ir, &root)) {
        fprintf(stderr, "ir-test: const prop + if prune failed\n");
        passed = false;
    } else {
        uint32_t second = ir->nodes[ir->nodes[root].first].next;
        if (ir->nodes[second].kind != TA_IR_SEQUENCE ||
            ir->nodes[ir->nodes[second].first].kind != TA_IR_F64_CONST ||
            ir->nodes[ir->nodes[second].first].bits != ((ta_binary64){.number = 7.0}).bits) {
            fprintf(stderr, "ir-test: const prop + if prune did not select then branch\n");
            passed = false;
        }
    }
    ta_ir_end(ir);

    return passed;
}

/* Nonconstant parameter reads keep constant propagation out of these liveness checks. */
static bool ta_test_cfg_stores(ta_test_pair *pair)
{
    bool passed = true;
    /* Both arms overwrite local 4; one arm alone must not kill its incoming value. A dead
     * assignment of a call result still evaluates the call, even when local 4 is read later. */
    for (uint32_t scenario = 0; scenario < 3; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 4, .local_count = 1,
            .parameter_types = {TA_NUMBER, TA_NUMBER, TA_NUMBER, TA_BOOLEAN}, .local_types = {TA_NUMBER}};
        ir->function = &pair->function;
        uint32_t value = scenario == 2 ? ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = 0, .type = TA_NUMBER}) : ta_test_local(ir, 0, TA_NUMBER);
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_NUMBER, .value = value});
        uint32_t then_store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_NUMBER,
            .value = ta_test_local(ir, 1, TA_NUMBER)});
        uint32_t else_store = scenario == 1 ? 0 : ta_ir_local_set(ir, (ta_ir_local_set_fields){
            .local = 4, .variable = TA_NUMBER, .value = ta_test_local(ir, 2, TA_NUMBER)});
        uint32_t branch = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
            .condition = ta_test_local(ir, 3, TA_BOOLEAN),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&then_store, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&else_store, else_store ? 1u : 0u}})});
        uint32_t steps[] = {store, branch, ta_test_local(ir, 4, TA_NUMBER)};
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {steps, 3}});
        bool optimized = ta_ir_verify(ir, root) && ta_ir_optimize(ir, &root) && ta_ir_verify(ir, root);
        bool kept = ir->nodes[store].kind == TA_IR_LOCAL_SET && ir->nodes[store].parent != 0;
        bool effect_kept = scenario != 2 || (ir->nodes[value].kind == TA_IR_CALL_DEFINITION &&
            ir->nodes[value].parent != 0 && ir->nodes[ir->nodes[value].parent].kind == TA_IR_DROP &&
            ir->nodes[ir->nodes[value].parent].parent == root);
        if (!optimized || kept != (scenario == 1) || !effect_kept ||
            ir->nodes[then_store].kind != TA_IR_LOCAL_SET || ir->nodes[then_store].parent == 0 ||
            (else_store && (ir->nodes[else_store].kind != TA_IR_LOCAL_SET || ir->nodes[else_store].parent == 0))) {
            fprintf(stderr, "ir-test: CFG %s store liveness failed (optimized %u, kept %u, effect %u)\n",
                scenario == 0 ? "both-arm overwrite" : scenario == 1 ? "asymmetric" : "effectful RHS",
                (unsigned)optimized, (unsigned)kept, (unsigned)effect_kept);
            passed = false;
        }
        ta_ir_end(ir);
    }

    /* The store is read only on the next iteration, before a second overwrite on the exit path. */
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 2, .local_count = 1,
        .parameter_types = {TA_NUMBER, TA_BOOLEAN}, .local_types = {TA_NUMBER}};
    ir->function = &pair->function;
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t observed = ta_test_local(ir, 2, TA_NUMBER);
    uint32_t observe = ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0, .variable = TA_NUMBER, .value = observed});
    uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 2, .variable = TA_NUMBER,
        .value = ta_test_local(ir, 0, TA_NUMBER)});
    ta_ir_attach(ir, loop, observe);
    ta_ir_attach(ir, loop, store);
    ta_ir_attach(ir, loop, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = loop,
        .condition = ta_test_local(ir, 1, TA_BOOLEAN)}));
    uint32_t overwrite = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 2, .variable = TA_NUMBER,
        .value = ta_test_local(ir, 0, TA_NUMBER)});
    uint32_t steps[] = {loop, overwrite, ta_test_local(ir, 2, TA_NUMBER)};
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_NUMBER, .body = {steps, 3}});
    if (!ta_ir_verify(ir, root) || !ta_ir_optimize(ir, &root) || !ta_ir_verify(ir, root) ||
        ir->nodes[store].kind != TA_IR_LOCAL_SET || ir->nodes[store].parent != loop ||
        ir->nodes[observed].kind != TA_IR_LOCAL_GET || ir->nodes[observed].index != 2) {
        fprintf(stderr, "ir-test: CFG loop back-edge store was lost\n");
        passed = false;
    }
    ta_ir_end(ir);
    return passed;
}

/* A throwing call, an explicit throw, and a suspension can reach the catch's read before the
 * normal-path overwrite. The catch target is a block exit, not the try_table's fallthrough. */
static bool ta_test_cfg_transfers(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 3; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 3, .local_count = 1,
            .parameter_types = {TA_DYNAMIC, TA_DYNAMIC, TA_BOOLEAN}, .local_types = {TA_DYNAMIC}};
        ir->function = &pair->function;
        uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
        uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
        uint32_t region = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID});
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 3, .variable = TA_DYNAMIC,
            .value = ta_test_local(ir, 0, TA_DYNAMIC)});
        uint32_t transfer;
        if (scenario == 0)
            transfer = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
                (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC})});
        else if (scenario == 1) {
            uint32_t thrown = ta_test_local(ir, 1, TA_DYNAMIC);
            transfer = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {&thrown, 1}});
        } else {
            uint32_t arguments[] = {ta_test_local(ir, 2, TA_BOOLEAN), ta_test_local(ir, 1, TA_DYNAMIC)};
            transfer = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir,
                (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
                    .type = TA_DYNAMIC, .arguments = {arguments, 2}})});
        }
        ta_ir_attach(ir, done, ta_ir_drop(ir, (ta_ir_drop_fields){.value = caught}));
        ta_ir_attach(ir, caught, region);
        ta_ir_attach(ir, region, store);
        ta_ir_attach(ir, region, transfer);
        ta_ir_attach(ir, region, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 3, .variable = TA_DYNAMIC,
            .value = ta_test_local(ir, 1, TA_DYNAMIC)}));
        ta_ir_attach(ir, region, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
        ta_ir_attach(ir, caught, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
        uint32_t read = ta_test_local(ir, 3, TA_DYNAMIC);
        ta_ir_attach(ir, done, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
            .variable = TA_DYNAMIC, .value = read}));
        uint32_t root = done;
        if (!ta_ir_verify(ir, root) || !ta_ir_optimize(ir, &root) || !ta_ir_verify(ir, root) ||
            ir->nodes[store].kind != TA_IR_LOCAL_SET || ir->nodes[store].parent != region ||
            ir->nodes[read].kind != TA_IR_LOCAL_GET || ir->nodes[read].index != 3) {
            fprintf(stderr, "ir-test: CFG %s lost the catch-path store\n",
                scenario == 0 ? "throwing call" : scenario == 1 ? "throw" : "suspension");
            passed = false;
        }
        ta_ir_end(ir);
    }
    return passed;
}

/* Frame locals are the union at calls, not every local read anywhere in the function. In
 * particular, an argument's last use and a call result do not keep their old slots alive. */
static bool ta_test_frame_live(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 3, .local_count = 5,
        .parameter_types = {TA_DYNAMIC, TA_DYNAMIC, TA_BOOLEAN},
        .local_types = {TA_DYNAMIC, TA_DYNAMIC, TA_DYNAMIC, TA_DYNAMIC, TA_DYNAMIC}};
    ir->function = &pair->function;
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 3, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 1, TA_DYNAMIC)}));
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 4, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 0, TA_DYNAMIC)}));
    uint32_t argument = ta_test_local(ir, 4, TA_DYNAMIC);
    ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
        (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC, .arguments = {&argument, 1}})}));
    ta_ir_attach(ir, root, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 3, TA_DYNAMIC)}));
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 5, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 1, TA_DYNAMIC)}));
    uint32_t arguments[] = {ta_test_local(ir, 2, TA_BOOLEAN), ta_test_local(ir, 5, TA_DYNAMIC)};
    ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_intrinsic(ir,
        (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
            .type = TA_DYNAMIC, .arguments = {arguments, 2}})}));
    ta_ir_attach(ir, root, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 5, TA_DYNAMIC)}));
    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 6, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 1, TA_DYNAMIC)}));
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    uint32_t region = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID});
    ta_ir_attach(ir, root, done);
    ta_ir_attach(ir, done, ta_ir_drop(ir, (ta_ir_drop_fields){.value = caught}));
    ta_ir_attach(ir, caught, region);
    ta_ir_attach(ir, region, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
        (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC})}));
    ta_ir_attach(ir, region, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 6, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 1, TA_DYNAMIC)}));
    ta_ir_attach(ir, region, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
    ta_ir_attach(ir, caught, ta_ir_br(ir, (ta_ir_br_fields){.label = done}));
    ta_ir_attach(ir, done, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0, .variable = TA_DYNAMIC,
        .value = ta_test_local(ir, 6, TA_DYNAMIC)}));
    uint8_t live[8] = {0}; /* parameter_count + local_count, including unused slot 7. */
    static const uint8_t expected[] = {0, 1, 1, 1, 0, 1, 1, 0};
    bool passed = ta_ir_verify(ir, root) && ta_ir_frame_live(ir, root, live);
    for (uint32_t local = 0; local < sizeof live; ++local)
        if (live[local] != expected[local]) {
            fprintf(stderr, "ir-test: frame union local %u is %u, expected %u\n", local,
                (unsigned)live[local], (unsigned)expected[local]);
            passed = false;
        }
    ta_ir_end(ir);

    /* Reads without a call, and a local assigned only after a call, need no preserved slot. */
    for (uint32_t called = 0; called < 2; ++called) {
        ta_test_begin(pair);
        ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 1, .local_count = 1,
            .parameter_types = {TA_DYNAMIC}, .local_types = {TA_DYNAMIC}};
        ir->function = &pair->function;
        uint32_t value = called ? ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = 0, .type = TA_DYNAMIC}) : ta_test_local(ir, 0, TA_DYNAMIC);
        uint32_t steps[] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 1,
            .variable = TA_DYNAMIC, .value = value}), ta_test_local(ir, 1, TA_DYNAMIC)};
        root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 2}});
        uint8_t empty[2] = {0};
        if (!ta_ir_verify(ir, root) || !ta_ir_frame_live(ir, root, empty) || empty[0] || empty[1]) {
            fprintf(stderr, "ir-test: frame liveness kept %s locals\n", called ? "call-result" : "call-free");
            passed = false;
        }
        ta_ir_end(ir);
    }
    return passed;
}

/* These are operational plans, not a second listing of structured tree nodes. In particular,
 * ordinary arithmetic shares a leader, while jump, catch and resume destinations start one. */
static bool ta_test_continuation_steps(const char *name, const ta_continuation_plan *plan,
    const ta_continuation_plan *expected)
{
    if (plan->count != expected->count || plan->maximum != expected->maximum) {
        fprintf(stderr, "ir-test: %s continuation size %u/%u, expected %u/%u\n", name,
            plan->count, plan->maximum, expected->count, expected->maximum);
        return false;
    }
    for (uint32_t index = 0; index < plan->count; ++index) {
        const ta_continuation_step *step = &plan->steps[index], *want = &expected->steps[index];
        if (step->kind != want->kind || step->height != want->height || step->pops != want->pops ||
            step->result != want->result || step->leader != want->leader || step->suspend != want->suspend ||
            step->pops > step->height || (step->pops != 0 && (step->arguments == NULL ||
                memcmp(step->arguments, want->arguments, step->pops) != 0))) {
            fprintf(stderr, "ir-test: %s continuation step %u has wrong operation, operands or leader\n", name, index);
            fprintf(stderr, "  actual/expected: kind %u/%u height %u/%u pops %u/%u result %u/%u leader %u/%u suspend %u/%u\n",
                (unsigned)step->kind, (unsigned)want->kind, step->height, want->height, step->pops, want->pops,
                (unsigned)step->result, (unsigned)want->result, (unsigned)step->leader, (unsigned)want->leader,
                (unsigned)step->suspend, (unsigned)want->suspend);
            return false;
        }
    }
    return true;
}

static bool ta_test_continuation_operands(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    ir->result = TA_NUMBER;
    uint32_t arguments[] = {
        ta_test_local(ir, 0, TA_BOOLEAN), ta_test_local(ir, 1, TA_DYNAMIC)
    };
    uint32_t yielded = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
        .intrinsic = TA_INTRINSIC_GENERATOR_YIELD, .type = TA_DYNAMIC, .arguments = {arguments, 2}});
    uint32_t called = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = 37, .type = TA_NUMBER, .arguments = {&yielded, 1}});
    uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_binary(ir,
        (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
            .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 7}), .right = called})});
    static const uint8_t yield_arguments[] = {TA_BOOLEAN, TA_DYNAMIC};
    static const uint8_t dynamic_argument[] = {TA_DYNAMIC};
    static const uint8_t number_arguments[] = {TA_NUMBER, TA_NUMBER};
    ta_continuation_step steps[] = {
        {.kind = TA_IR_F64_CONST, .height = 0, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_BOOLEAN},
        {.kind = TA_IR_LOCAL_GET, .height = 2, .result = TA_DYNAMIC},
        {.kind = TA_IR_CALL_INTRINSIC, .height = 3, .pops = 2, .arguments = yield_arguments,
            .result = TA_DYNAMIC, .suspend = true},
        {.kind = TA_IR_CALL_DEFINITION, .height = 2, .pops = 1, .arguments = dynamic_argument,
            .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_BINARY, .height = 2, .pops = 2, .arguments = number_arguments,
            .result = TA_NUMBER},
        {.kind = TA_IR_RETURN, .height = 1, .pops = 1, .arguments = number_arguments, .result = TA_VOID}
    };
    ta_continuation_plan plan = {0}, expected = {.count = 7, .maximum = 3, .steps = steps};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &plan) &&
        ta_test_continuation_steps("pending operand", &plan, &expected);
    if (passed) {
        passed = plan.steps[3].node == yielded && plan.steps[3].index == TA_INTRINSIC_GENERATOR_YIELD &&
            plan.steps[4].node == called && plan.steps[4].index == 37 &&
            plan.steps[3].height - plan.steps[3].pops == 1;
        for (uint32_t index = 0; index < plan.count; ++index)
            passed &= plan.steps[index].handler == UINT32_MAX;
    }
    if (!passed) fprintf(stderr, "ir-test: continuation pending operand or symbolic call failed\n");
    ta_ir_end(ir);
    return passed;
}

static bool ta_test_continuation_conditional(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    ir->result = TA_NUMBER;
    uint32_t choice = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_NUMBER,
        .condition = ta_test_local(ir, 0, TA_BOOLEAN)});
    uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){0});
    uint32_t otherwise = ta_ir_else(ir, (ta_ir_else_fields){0});
    ta_ir_attach(ir, choice, then);
    ta_ir_attach(ir, choice, otherwise);
    ta_ir_attach(ir, then, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 11}));
    ta_ir_attach(ir, otherwise, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 12}));
    uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_binary(ir,
        (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
            .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 5}), .right = choice})});
    static const uint8_t condition[] = {TA_BOOLEAN};
    static const uint8_t numbers[] = {TA_NUMBER, TA_NUMBER};
    ta_continuation_step steps[] = {
        {.kind = TA_IR_F64_CONST, .height = 0, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_BOOLEAN},
        {.kind = TA_IR_IF, .height = 2, .pops = 1, .arguments = condition, .result = TA_VOID},
        {.kind = TA_IR_F64_CONST, .height = 1, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_BR, .height = 2, .result = TA_VOID},
        {.kind = TA_IR_F64_CONST, .height = 1, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_BINARY, .height = 2, .pops = 2, .arguments = numbers,
            .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_RETURN, .height = 1, .pops = 1, .arguments = numbers, .result = TA_VOID}
    };
    ta_continuation_plan plan = {0}, expected = {.count = 8, .maximum = 2, .steps = steps};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &plan) &&
        ta_test_continuation_steps("conditional join", &plan, &expected);
    if (passed) passed = plan.steps[2].node == choice && plan.steps[2].branch.target == 5 &&
        plan.steps[2].branch.base == 1 && plan.steps[2].branch.result == TA_VOID &&
        plan.steps[4].branch.target == 6 && plan.steps[4].branch.result == TA_VOID;
    ta_ir_end(ir);

    /* A value-carrying block exit keeps the outer operand below its joined result. */
    ta_test_begin(pair);
    ir = &pair->ir;
    ir->result = TA_NUMBER;
    uint32_t joined = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_NUMBER});
    uint32_t transfer = ta_ir_br(ir, (ta_ir_br_fields){.label = joined,
        .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 9})});
    ta_ir_attach(ir, joined, transfer);
    root = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_binary(ir,
        (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
            .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 5}), .right = joined})});
    plan = (ta_continuation_plan){0};
    bool joined_passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &plan) &&
        plan.count == 5 && plan.maximum == 2;
    if (joined_passed) joined_passed = plan.steps[2].node == transfer &&
        plan.steps[2].kind == TA_IR_BR && plan.steps[2].height == 2 &&
        plan.steps[2].branch.target == 3 && plan.steps[2].branch.base == 1 &&
        plan.steps[2].branch.result == TA_NUMBER && plan.steps[3].leader &&
        plan.steps[3].kind == TA_IR_BINARY && plan.steps[3].height == 2;
    passed &= joined_passed;
    if (!passed) fprintf(stderr, "ir-test: continuation conditional or value-join targets failed\n");
    ta_ir_end(ir);
    return passed;
}

static bool ta_test_continuation_loops(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    ta_ir_attach(ir, done, loop);
    uint32_t exit = ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = done,
        .condition = ta_test_local(ir, 0, TA_BOOLEAN)});
    uint32_t repeat = ta_ir_br(ir, (ta_ir_br_fields){.label = loop});
    ta_ir_attach(ir, loop, exit);
    ta_ir_attach(ir, loop, repeat);
    uint32_t body[] = {done, ta_ir_drop(ir, (ta_ir_drop_fields){.value =
        ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 9})})};
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {body, 2}});
    static const uint8_t condition[] = {TA_BOOLEAN}, number[] = {TA_NUMBER};
    ta_continuation_step steps[] = {
        {.kind = TA_IR_LOCAL_GET, .height = 0, .result = TA_BOOLEAN, .leader = true},
        {.kind = TA_IR_BR_IF, .height = 1, .pops = 1, .arguments = condition, .result = TA_VOID},
        {.kind = TA_IR_BR, .height = 0, .result = TA_VOID, .leader = true},
        {.kind = TA_IR_F64_CONST, .height = 0, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_DROP, .height = 1, .pops = 1, .arguments = number, .result = TA_VOID}
    };
    ta_continuation_plan plan = {0}, expected = {.count = 5, .maximum = 1, .steps = steps};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &plan) &&
        ta_test_continuation_steps("loop", &plan, &expected);
    if (passed) passed = plan.steps[1].node == exit && plan.steps[1].branch.target == 3 &&
        plan.steps[1].branch.base == 0 && plan.steps[1].branch.result == TA_VOID &&
        plan.steps[2].node == repeat && plan.steps[2].branch.target == 0 &&
        plan.steps[2].branch.base == 0 && plan.steps[2].branch.result == TA_VOID;
    ta_ir_end(ir);

    /* A table's last edge is its default. A target at count exits the fragment; case and end
     * metadata must not consume continuation indices or turn the loop header into node IDs. */
    ta_test_begin(pair);
    ir = &pair->ir;
    done = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    ta_ir_attach(ir, done, loop);
    uint32_t table = ta_ir_br_table(ir, (ta_ir_br_table_fields){.count = 1,
        .index = ta_test_local(ir, 0, TA_BOOLEAN)});
    ta_ir_attach(ir, table, ta_ir_case(ir, (ta_ir_case_fields){.label = loop}));
    ta_ir_attach(ir, table, ta_ir_case(ir, (ta_ir_case_fields){.label = done}));
    ta_ir_attach(ir, loop, table);
    plan = (ta_continuation_plan){0};
    bool table_passed = ta_ir_verify(ir, done) && ta_ir_continuations(ir, done, &plan) &&
        plan.count == 2 && plan.maximum == 1;
    if (table_passed) {
        const ta_continuation_step *step = &plan.steps[1];
        table_passed = plan.steps[0].leader && step->kind == TA_IR_BR_TABLE && step->node == table &&
            step->height == 1 && step->pops == 1 && step->arguments != NULL && step->arguments[0] == TA_BOOLEAN &&
            step->result == TA_VOID && step->branch_count == 2 && step->branches != NULL;
        if (table_passed) table_passed = step->branches[0].target == 0 &&
            step->branches[1].target == plan.count && step->branches[0].base == 0 &&
            step->branches[1].base == 0 && step->branches[0].result == TA_VOID &&
            step->branches[1].result == TA_VOID;
    }
    passed &= table_passed;
    if (!passed) fprintf(stderr, "ir-test: continuation loop or table targets failed\n");
    ta_ir_end(ir);
    return passed;
}

static bool ta_test_continuation_exception(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    ir->result = TA_NUMBER;
    uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    uint32_t region = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID});
    uint32_t argument = ta_test_local(ir, 1, TA_DYNAMIC);
    uint32_t called = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = 17, .type = TA_DYNAMIC, .arguments = {&argument, 1}});
    ta_ir_attach(ir, region, ta_ir_drop(ir, (ta_ir_drop_fields){.value = called}));
    uint32_t condition = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
        .condition = ta_test_local(ir, 0, TA_BOOLEAN)});
    uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){0});
    ta_ir_attach(ir, condition, then);
    uint32_t thrown = ta_test_local(ir, 2, TA_DYNAMIC);
    uint32_t transfer = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {&thrown, 1}});
    ta_ir_attach(ir, then, transfer);
    ta_ir_attach(ir, region, condition);
    ta_ir_attach(ir, caught, region);
    ta_ir_attach(ir, caught, ta_test_local(ir, 3, TA_DYNAMIC));
    uint32_t landing = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = 19, .type = TA_NUMBER, .arguments = {&caught, 1}});
    uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_binary(ir,
        (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
            .left = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 7}), .right = landing})});
    static const uint8_t dynamic[] = {TA_DYNAMIC}, boolean[] = {TA_BOOLEAN}, numbers[] = {TA_NUMBER, TA_NUMBER};
    ta_continuation_step steps[] = {
        {.kind = TA_IR_F64_CONST, .height = 0, .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_DYNAMIC},
        {.kind = TA_IR_CALL_DEFINITION, .height = 2, .pops = 1, .arguments = dynamic,
            .result = TA_DYNAMIC},
        {.kind = TA_IR_DROP, .height = 2, .pops = 1, .arguments = dynamic, .result = TA_VOID},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_BOOLEAN},
        {.kind = TA_IR_IF, .height = 2, .pops = 1, .arguments = boolean, .result = TA_VOID},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_DYNAMIC, .leader = true},
        {.kind = TA_IR_THROW, .height = 2, .pops = 1, .arguments = dynamic, .result = TA_VOID},
        {.kind = TA_IR_LOCAL_GET, .height = 1, .result = TA_DYNAMIC, .leader = true},
        {.kind = TA_IR_CALL_DEFINITION, .height = 2, .pops = 1, .arguments = dynamic,
            .result = TA_NUMBER, .leader = true},
        {.kind = TA_IR_BINARY, .height = 2, .pops = 2, .arguments = numbers,
            .result = TA_NUMBER},
        {.kind = TA_IR_RETURN, .height = 1, .pops = 1, .arguments = numbers, .result = TA_VOID}
    };
    ta_continuation_plan plan = {0}, expected = {.count = 12, .maximum = 2, .steps = steps};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &plan) &&
        ta_test_continuation_steps("exception landing", &plan, &expected);
    if (passed) passed = plan.steps[2].node == called && plan.steps[2].handler == 9 &&
        plan.steps[2].handler_base == 1 && plan.steps[7].node == transfer &&
        plan.steps[7].handler == 9 && plan.steps[7].handler_base == 1 &&
        plan.steps[9].node == landing && plan.steps[9].handler == UINT32_MAX;
    if (!passed) fprintf(stderr, "ir-test: continuation exception landing failed\n");
    ta_ir_end(ir);
    return passed;
}

static bool ta_test_continuation_arena(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t root = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1});
    size_t capacity = ir->arena->capacity;
    size_t used = ir->arena->used;
    ir->arena->capacity = ir->arena->used;
    ta_continuation_plan plan = {0};
    bool passed = !ta_ir_continuations(ir, root, &plan) && ir->arena->used == used &&
        plan.count == 0 && plan.maximum == 0 && plan.steps == NULL;
    ir->arena->capacity = capacity;
    ta_ir_end(ir);

    /* With space, the same fragment is exactly one operational step, not an implicit return. */
    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1});
    plan = (ta_continuation_plan){0};
    passed &= ta_ir_continuations(ir, root, &plan) && plan.count == 1 && plan.maximum == 1 &&
        plan.steps[0].kind == TA_IR_F64_CONST && plan.steps[0].node == root &&
        plan.steps[0].height == 0 && plan.steps[0].pops == 0 && plan.steps[0].result == TA_NUMBER &&
        plan.steps[0].leader && !plan.steps[0].suspend;
    if (!passed) fprintf(stderr, "ir-test: continuation arena refusal or fragment boundary failed\n");
    ta_ir_end(ir);
    return passed;
}

/* Verification is independent of optimization and emission, and never mutates the machine. */
static bool ta_test_verification(ta_test_pair *pair)
{
    bool passed = true;
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t root = ta_test_control_tree(ir);
    passed &= ta_ir_represent(ir) && ta_ir_verify(ir, root);
    size_t bytes = (size_t)ir->count * sizeof *ir->nodes;
    if (bytes > sizeof pair->hand.scratch) return false;
    memcpy(pair->hand.scratch, ir->nodes, bytes);
    passed &= ta_ir_emit(ir, &pair->tree.body, root);
    passed &= memcmp(pair->hand.scratch, ir->nodes, bytes) == 0 && ta_ir_verify(ir, root);

    uint32_t child = ir->nodes[root].first;
    ta_ir_node saved = ir->nodes[child];
    ir->nodes[child].next = child;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[child] = saved;
    ir->nodes[child].parent = child;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[child] = saved;
    ir->nodes[child].first = ir->count;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[child] = saved;
    ir->nodes[child].last = 0;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[child] = saved;
    passed &= ta_ir_verify(ir, root);
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_NEG});
    passed &= !ta_ir_verify(ir, root); /* A required operand is missing. */
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_VALUE_NUMBER, .type = TA_DYNAMIC});
    passed &= !ta_ir_verify(ir, root); /* A required intrinsic argument is missing. */
    ta_ir_attach(ir, root, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 3}));
    passed &= ta_ir_verify(ir, root);
    ir->nodes[root].type = TA_NUMBER;
    passed &= !ta_ir_verify(ir, root); /* A boxed result is not an unboxed number. */
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    uint32_t elsewhere = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    root = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    ta_ir_attach(ir, root, ta_ir_br(ir, (ta_ir_br_fields){.label = elsewhere}));
    passed &= !ta_ir_verify(ir, root);
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID});
    ta_ir_attach(ir, root, ta_ir_br(ir, (ta_ir_br_fields){.label = root}));
    ta_ir_attach(ir, root, ta_ir_then(ir, (ta_ir_then_fields){0}));
    passed &= !ta_ir_verify(ir, root); /* The condition is outside the if's label. */
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    ir->result = TA_DYNAMIC;
    root = ta_ir_return(ir, (ta_ir_return_fields){0});
    passed &= !ta_ir_verify(ir, root);
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    ta_ir_attach(ir, root, root);
    passed &= ir->failed;
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    child = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    ta_ir_attach(ir, root, child);
    ta_ir_attach(ir, child, root);
    passed &= ir->failed;
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
    uint32_t branch = ta_ir_br_table(ir, (ta_ir_br_table_fields){.count = 0,
        .index = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})});
    ta_ir_attach(ir, root, branch);
    ta_ir_attach(ir, branch, ta_ir_case(ir, (ta_ir_case_fields){.label = root}));
    passed &= ta_ir_verify(ir, root);
    ir->nodes[branch].index = 1; /* The table declares a case it does not supply. */
    passed &= !ta_ir_verify(ir, root);
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1});
    size_t saved_top = ir->arena->capacity;
    ir->arena->capacity = ir->arena->used;
    passed &= !ta_ir_emit(ir, &pair->tree.body, root) && ir->exhausted && pair->tree.code.length == 0;
    ir->arena->capacity = saved_top;
    ta_ir_end(ir);
    if (!passed) fprintf(stderr, "ir-test: independent machine verification failed\n");
    return passed;
}

static bool ta_test_signatures(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_NUMBER}, .result_type = TA_NUMBER};
    pair->tree.program.functions = &pair->function;
    pair->tree.program.function_count = 1;
    ir->program = &pair->tree.program;
    uint32_t argument = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_ir_double_bits(7), .type = TA_DYNAMIC});
    uint32_t root = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_NUMBER,
        .arguments = {&argument, 1}});
    bool passed = !ta_ir_verify(ir, root) && ta_ir_prepare(ir, &root, false) && ta_ir_verify(ir, root);
    passed &= ir->nodes[ir->nodes[root].first].kind == TA_IR_UNARY; /* The argument is explicitly unboxed. */
    pair->tree.program.intrinsic_count = 3;
    passed &= ta_ir_verify(ir, root) && ir->nodes[root].index == 0; /* Imports do not renumber definitions. */
    ir->nodes[root].index = 1;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[root].index = 0;
    ir->nodes[root].type = TA_DYNAMIC;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[root].type = TA_NUMBER;
    ta_ir_attach(ir, root, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 2}));
    passed &= !ta_ir_verify(ir, root);
    ta_ir_end(ir);

    ta_test_begin(pair);
    ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_NUMBER}, .result_type = TA_NUMBER};
    ir->function = &pair->function;
    root = ta_test_local(ir, 1, TA_NUMBER);
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[root].index = 0;
    passed &= ta_ir_verify(ir, root);
    ir->nodes[root].type = TA_DYNAMIC;
    passed &= !ta_ir_verify(ir, root);
    ta_ir_end(ir);
    if (!passed) fprintf(stderr, "ir-test: symbolic signatures failed\n");
    return passed;
}

/* Both targets accept the same unoptimized, representation-complete program. Selecting WebAssembly
 * never builds bytecode; selecting bytecode never walks the WebAssembly encoding recipes. */
static bool ta_test_pipeline(ta_test_pair *pair)
{
    bool passed = (unsigned)TA_IR_OP_F64_ADD != (unsigned)TA_OP_F64_ADD;
    static const uint32_t targets[] = {TA_TINYSCRIPT_TARGET_BYTECODE, TA_TINYSCRIPT_TARGET_WASM};
    for (size_t target = 0; target < sizeof targets / sizeof targets[0]; ++target)
        for (uint32_t optimize = 0; optimize < 2; ++optimize) {
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            pair->function = (ta_function){.result_type = TA_DYNAMIC};
            pair->tree.body.function = &pair->function;
            pair->tree.program.target = targets[target];
            pair->tree.program.functions = &pair->function;
            pair->tree.program.function_count = 1;
            if (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE) pair->tree.body.writer.output = NULL;
            ir->result = TA_DYNAMIC;
            ir->function = &pair->function;
            ir->program = &pair->tree.program;
            uint32_t sum = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_F64_ADD,
                .left = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                    .definition = 0, .type = TA_DYNAMIC, .site = TA_TEST_SITE}),
                .right = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 4})});
            uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = sum, .site = TA_TEST_SITE});
            passed &= ta_ir_prepare(ir, &root, optimize != 0) && ta_ir_verify(ir, root);
            if (!optimize) passed &= ir->nodes[ir->nodes[root].first].kind == TA_IR_CALL_INTRINSIC && ir->nodes[sum].kind == TA_IR_BINARY;
            passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
            passed &= (pair->function.bc_code.length != 0) == (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE);
            passed &= (pair->function.code.length != 0) == (targets[target] == TA_TINYSCRIPT_TARGET_WASM);
            if (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE)
                passed &= pair->function.code.data == NULL && pair->tree.code.length == 0 &&
                    pair->tree.program.calls == NULL && pair->tree.program.positions == NULL &&
                    pair->tree.program.bc_calls != NULL;
            ta_ir_end(ir);
        }
    for (size_t target = 0; target < sizeof targets / sizeof targets[0]; ++target) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.local_count = 1, .local_types = {TA_NUMBER}, .result_type = TA_DYNAMIC};
        pair->tree.body.function = &pair->function;
        pair->tree.program.target = targets[target];
        if (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE) pair->tree.body.writer.output = NULL;
        passed &= ta_body_series_begin(&pair->tree.body, &pair->tree.arena);
        uint32_t root = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_NUMBER,
            .value = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 7})});
        passed &= ta_ir_prepare(ir, &root, true) && ta_ir_emit_code(ir, &pair->tree.body, root);
        ta_ir_end(ir);
        ta_ir_begin(ir, &pair->tree.arena);
        ir->result = TA_DYNAMIC;
        root = ta_ir_return(ir, (ta_ir_return_fields){.value = ta_test_local(ir, 0, TA_NUMBER)});
        passed &= ta_ir_prepare(ir, &root, true) && ta_ir_emit_code(ir, &pair->tree.body, root);
        passed &= ta_body_finish(&pair->tree.body) && pair->tree.body.bc_series == NULL;
        passed &= (pair->function.bc_code.length != 0) == (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE);
        passed &= (pair->function.code.length != 0) == (targets[target] == TA_TINYSCRIPT_TARGET_WASM);
        if (targets[target] == TA_TINYSCRIPT_TARGET_BYTECODE)
            passed &= pair->function.code.data == NULL && pair->tree.code.length == 0 &&
                pair->tree.program.calls == NULL && pair->tree.program.positions == NULL;
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: selected-target pipeline failed\n");
    return passed;
}

/* A speculative body must not make an inferred recursive signature look settled after rollback.
 * Retrying also discards the first attempt's call patches and source positions on either target. */
static bool ta_test_emission_transaction(ta_test_pair *pair)
{
    bool passed = true;
    static const uint32_t targets[] = {TA_TINYSCRIPT_TARGET_BYTECODE, TA_TINYSCRIPT_TARGET_WASM};
    for (size_t target = 0; target < sizeof targets / sizeof targets[0]; ++target) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.result_type = TA_DYNAMIC};
        pair->tree.body.function = &pair->function;
        pair->tree.program.target = targets[target];
        pair->tree.program.code = pair->tree.code;
        pair->tree.program.functions = &pair->function;
        pair->tree.program.function_count = 1;
        pair->tree.body.writer.output = targets[target] == TA_TINYSCRIPT_TARGET_WASM ? &pair->tree.program.code : NULL;
        ir->result = TA_DYNAMIC;
        ir->function = &pair->function;
        ir->program = &pair->tree.program;
        uint32_t value = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = 0, .type = TA_DYNAMIC, .site = TA_TEST_SITE});
        uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = value});
        passed &= ta_ir_prepare(ir, &root, false);
        ta_emission_mark mark = ta_mark_emission(&pair->tree.body);
        passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
        passed &= ta_function_written(&pair->function);
        ta_restore_emission(&pair->tree.body, &mark);
        passed &= !ta_function_written(&pair->function) && pair->function.code.length == 0 &&
            pair->function.bc_code.length == 0 && pair->tree.program.code.length == 0 &&
            pair->tree.program.calls == NULL && pair->tree.program.positions == NULL &&
            pair->tree.program.bc_calls == NULL && pair->tree.program.bc_positions == NULL;
        passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
        passed &= ta_function_written(&pair->function);
        ta_emission_mark completed = ta_mark_emission(&pair->tree.body);
        passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
        ta_restore_emission(&pair->tree.body, &completed);
        passed &= ta_function_written(&pair->function) &&
            pair->function.code.data == completed.code.data && pair->function.code.length == completed.code.length &&
            pair->function.bc_code.data == completed.bc_code.data && pair->function.bc_code.length == completed.bc_code.length;
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: emission transaction failed\n");
    return passed;
}

int main(void)
{
    ta_test_pair *pair = calloc(1, sizeof *pair);
    if (pair == NULL) return 1;
    bool passed = ta_test_box(pair);
    passed &= ta_test_calls_and_throws(pair);
    passed &= ta_test_control(pair);
    passed &= ta_test_printer(pair);
    passed &= ta_test_representation(pair);
    passed &= ta_test_depth(pair);
    passed &= ta_test_optimize(pair);
    passed &= ta_test_cfg_stores(pair);
    passed &= ta_test_cfg_transfers(pair);
    passed &= ta_test_frame_live(pair);
    passed &= ta_test_continuation_operands(pair);
    passed &= ta_test_continuation_conditional(pair);
    passed &= ta_test_continuation_loops(pair);
    passed &= ta_test_continuation_exception(pair);
    passed &= ta_test_continuation_arena(pair);
    passed &= ta_test_verification(pair);
    passed &= ta_test_signatures(pair);
    passed &= ta_test_pipeline(pair);
    passed &= ta_test_emission_transaction(pair);
    free(pair);
    if (!passed) return 1;
    printf("ir-test: the IR writes what the code helpers write\n");
    return 0;
}
