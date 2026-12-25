/* The machine assembler, conversions, independent verifier, optimizer and selected-target pipeline.
 * A local encoding oracle also checks WebAssembly bytes, import order, direct call references and
 * throw-site marks, without keeping the retired byte-writing compiler helpers in production. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ir.h"
#include "shadow.h"
#include "suspend.h"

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
    bool delivery_fixtures; /* Emit length-prefixed WASM modules for resume-delivery.mjs. */
    bool dispatch_fixtures, dispatch_large;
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
    bool emitted = ta_ir_prepare(&pair->ir, &root, false) && ta_ir_emit(&pair->ir, &pair->tree.body, root);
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
    (void)ta_definition_call(&pair->hand.body, 5, false);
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
    bool emitted = ta_ir_prepare(ir, &value, false) && ta_ir_emit(ir, &pair->tree.body, value);
    ta_ir_end(ir);
    if (!emitted || pair->tree.code.length != 2 + TA_TEST_DEPTH) {
        fprintf(stderr, "ir-test: a deep tree was not emitted whole\n");
        return false;
    }
    return true;
}

/* typeof reads only a value's tag: unlike a property read, it runs no guest code and reads
 * no mutable object state. Dominance and local writes still govern whether it can be reused. */
static bool ta_test_typeof_sharing(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 5; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 2};
        pair->function.parameter_types[0] = pair->function.parameter_types[1] = TA_DYNAMIC;
        ir->function = &pair->function;
        uint32_t argument = ta_test_local(ir, 0, TA_DYNAMIC);
        uint32_t first = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING, .arguments = {&argument, 1}});
        uint32_t middle = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        if (scenario == 1 || scenario == 2)
            middle = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = scenario - 1, .variable = TA_DYNAMIC,
                .value = ta_test_local(ir, 1, TA_DYNAMIC)});
        if (scenario == 3) {
            uint32_t input = ta_test_local(ir, 1, TA_DYNAMIC);
            uint32_t call = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_VALUE_NUMERIC_PLUS, .type = TA_NUMBER, .site = TA_TEST_SITE,
                .arguments = {&input, 1}});
            middle = ta_ir_drop(ir, (ta_ir_drop_fields){.value = call});
        }
        argument = scenario == 4 ? ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_PROPERTY_READ, .type = TA_DYNAMIC,
            .arguments = {(uint32_t[]){ta_test_local(ir, 0, TA_DYNAMIC), ta_test_local(ir, 1, TA_DYNAMIC)}, 2}}) :
            ta_test_local(ir, 0, TA_DYNAMIC);
        uint32_t second = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_VALUE_TYPEOF, .type = TA_STRING, .arguments = {&argument, 1}});
        uint32_t statements[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = first}), middle, second};
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_STRING, .body = {statements, 3}});
        ta_ir_share_boxes(ir, root);
        bool reused = scenario == 0 || scenario == 2 || scenario == 3;
        passed &= !ir->failed && ta_ir_verify(ir, root) && pair->function.local_count == (reused ? 1u : 0u);
        passed &= ir->nodes[ir->nodes[root].last].kind == (reused ? TA_IR_LOCAL_GET : TA_IR_CALL_INTRINSIC);
        passed &= !reused || (ir->nodes[ir->nodes[first].parent].kind == TA_IR_LOCAL_TEE &&
            ir->nodes[ir->nodes[root].last].index == 2);
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: typeof sharing lost a tag proof, write or effect\n");
    return passed;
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

/* Capture handles may move, but never the mutable binding reads or a lookup into a loop. */
static bool ta_test_capture_loads(ta_test_pair *pair)
{
    enum { UNUSED, BRANCH, LOOP, BOTH_ARMS, REASSIGNED, CALLEE_WRITTEN, CONDITIONAL, MULTIPLE,
        SHORT_SCRATCH, BOUNDED_SCRATCH, SCENARIOS };
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = 5, .local_count = 1,
            .parameter_types = {TA_BOOLEAN, TA_BOOLEAN, TA_BOOLEAN, TA_DYNAMIC, TA_DYNAMIC},
            .local_types = {TA_BOOLEAN}};
        ir->function = &pair->function;
        ir->program = &pair->tree.program;
        uint32_t arguments[] = {ta_test_local(ir, 4, TA_DYNAMIC),
            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})};
        uint32_t capture = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_CLOSURE_CELL, .type = TA_BOOLEAN, .arguments = {arguments, 2}});
        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 5, .variable = TA_BOOLEAN, .value = capture});
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        uint32_t arm = ta_ir_then(ir, (ta_ir_then_fields){0});
        if (scenario != CONDITIONAL)
            ta_ir_attach(ir, root, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&store, 1}}));
        else {
            /* Keep a sequence root so the conditional-definition guard, not the root-kind
             * guard, must reject sinking this store past the following observable write. */
            ta_ir_attach(ir, root, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
                .variable = TA_BOOLEAN, .value = ta_test_local(ir, 2, TA_BOOLEAN)}));
            ta_ir_attach(ir, arm, store);
            ta_ir_attach(ir, arm, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
                .variable = TA_BOOLEAN, .value = ta_test_local(ir, 2, TA_BOOLEAN)}));
        }
        if (scenario == REASSIGNED || scenario == CALLEE_WRITTEN)
            ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){
                .local = scenario == REASSIGNED ? 5u : 4u,
                .variable = scenario == REASSIGNED ? TA_BOOLEAN : TA_DYNAMIC,
                .value = ta_test_local(ir, scenario == REASSIGNED ? 1u : 3u,
                    scenario == REASSIGNED ? TA_BOOLEAN : TA_DYNAMIC)}));
        uint32_t handle = ta_test_local(ir, 5, TA_BOOLEAN);
        uint32_t read = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC, .arguments = {&handle, 1}});
        uint32_t observe = ta_ir_drop(ir, (ta_ir_drop_fields){.value = read});
        uint32_t cycle = 0;
        if (scenario == LOOP) {
            cycle = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
            ta_ir_attach(ir, cycle, observe);
            ta_ir_attach(ir, cycle, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = cycle,
                .condition = ta_test_local(ir, 1, TA_BOOLEAN)}));
            ta_ir_attach(ir, arm, cycle);
        } else if (scenario != UNUSED) ta_ir_attach(ir, arm, observe);
        else ta_ir_attach(ir, arm, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
            .variable = TA_BOOLEAN, .value = ta_test_local(ir, 1, TA_BOOLEAN)}));
        if (scenario == MULTIPLE) {
            uint32_t other = ta_test_local(ir, 5, TA_BOOLEAN);
            uint32_t value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC, .arguments = {&other, 1}});
            ta_ir_attach(ir, arm, ta_ir_drop(ir, (ta_ir_drop_fields){.value = value}));
        }
        uint32_t alternative = 0;
        if (scenario == BOTH_ARMS) {
            uint32_t other = ta_test_local(ir, 5, TA_BOOLEAN);
            uint32_t value = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                .intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC, .arguments = {&other, 1}});
            uint32_t drop = ta_ir_drop(ir, (ta_ir_drop_fields){.value = value});
            alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&drop, 1}});
        }
        ta_ir_attach(ir, root, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
            .condition = ta_test_local(ir, 0, TA_BOOLEAN), .consequent = arm, .alternative = alternative}));
        size_t capacity = ir->arena->capacity, used = ir->arena->used;
        if (scenario == SHORT_SCRATCH) ir->arena->capacity = used;
        if (scenario == BOUNDED_SCRATCH) {
            uint32_t locals = pair->function.parameter_count + pair->function.local_count;
            ir->arena->capacity = used + (size_t)locals * (sizeof(uint8_t) + 3 * sizeof(uint32_t)) + 4 * _Alignof(uint64_t);
        }
        bool checked = ta_ir_verify(ir, root) && ta_ir_optimize(ir, &root) && ta_ir_verify(ir, root);
        checked = checked && ir->arena->used == used;
        ir->arena->capacity = capacity;
        if (scenario == UNUSED) checked = checked && ir->nodes[capture].parent == 0;
        else if (scenario == BRANCH || scenario == LOOP || scenario == CONDITIONAL || scenario == MULTIPLE || scenario == BOUNDED_SCRATCH)
            checked = checked && ir->nodes[store].parent == arm && ir->nodes[arm].first == store;
        else {
            checked = checked && ir->nodes[capture].parent != 0;
            for (uint32_t at = capture; at != root && at != 0; at = ir->nodes[at].parent)
                checked = checked && ir->nodes[at].kind != TA_IR_THEN && ir->nodes[at].kind != TA_IR_ELSE &&
                    ir->nodes[at].kind != TA_IR_LOOP;
        }
        if (scenario != UNUSED)
            checked = checked && ir->nodes[read].parent == observe && ir->nodes[observe].parent == (cycle ? cycle : arm);
        if (!checked) fprintf(stderr, "ir-test: capture load scenario %u failed\n", scenario);
        passed &= checked;
        ta_ir_end(ir);
    }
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
    static const uint8_t expected[] = {0, 1, 1, 1, 0, 1, 1, 0};
    ta_frame_live *live = ta_allocate(ir->arena, sizeof *live + sizeof expected, _Alignof(ta_frame_live));
    if (live == NULL) return false;
    ta_zero(live, sizeof *live + sizeof expected);
    live->count = sizeof expected; /* Includes unused slot 7. */
    ta_continuation_plan plan = {0};
    ta_ir_continuation_outputs outputs = {.plan = &plan, .live = live};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &outputs) &&
        outputs.live == live && plan.count != 0;
    for (uint32_t local = 0; local < sizeof expected; ++local)
        if (live->locals[local] != expected[local]) {
            fprintf(stderr, "ir-test: frame union local %u is %u, expected %u\n", local,
                (unsigned)live->locals[local], (unsigned)expected[local]);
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
        live = ta_allocate(ir->arena, sizeof *live + 2, _Alignof(ta_frame_live));
        if (live == NULL) return false;
        ta_zero(live, sizeof *live + 2);
        live->count = 2;
        plan = (ta_continuation_plan){0};
        outputs = (ta_ir_continuation_outputs){.plan = &plan, .live = live};
        if (!ta_ir_verify(ir, root) || !ta_ir_continuations(ir, root, &outputs) ||
            outputs.live != live || live->locals[0] || live->locals[1]) {
            fprintf(stderr, "ir-test: frame liveness kept %s locals\n", called ? "call-result" : "call-free");
            passed = false;
        }
        ta_ir_end(ir);
    }

    /* DSE's earlier graph sees a read after the call, but preparation removes that dead
     * store and its read. Only the final graph may decide the saved frame and the plan. */
    ta_test_begin(pair);
    ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 1, .local_count = 1,
        .parameter_types = {TA_DYNAMIC}, .local_types = {TA_DYNAMIC}};
    ir->function = &pair->function;
    uint32_t read = ta_test_local(ir, 0, TA_DYNAMIC);
    uint32_t dead = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 1,
        .variable = TA_DYNAMIC, .value = read});
    uint32_t body[] = {ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
        (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC})}), dead};
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {body, 2}});
    passed &= ta_ir_prepare(ir, &root, true) && ir->nodes[read].parent == 0 &&
        ir->nodes[dead].kind != TA_IR_LOCAL_SET;
    live = ta_allocate(ir->arena, sizeof *live + 2, _Alignof(ta_frame_live));
    if (live == NULL) return false;
    ta_zero(live, sizeof *live + 2);
    live->count = 2;
    plan = (ta_continuation_plan){0};
    outputs = (ta_ir_continuation_outputs){.plan = &plan, .live = live};
    passed &= ta_ir_continuations(ir, root, &outputs) && outputs.live == live &&
        !live->locals[0] && !live->locals[1] && plan.count == 2 &&
        plan.steps[0].kind == TA_IR_CALL_DEFINITION && plan.steps[1].kind == TA_IR_DROP;
    ta_ir_end(ir);
    if (!passed) fprintf(stderr, "ir-test: final-graph frame liveness failed\n");
    return passed;
}

/* Ranges are over graph points, not lexical source order. Writes to an otherwise dead local
 * still conflict with another live local, and a default read reaches the common entry. */
static bool ta_test_frame_intervals(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 6; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        uint32_t count = scenario == 4 ? TA_FRAME_LOCAL_INTERVALS + 1 : scenario == 5 ? TA_FRAME_LOCAL_INTERVALS : 3;
        pair->function = (ta_function){.parameter_count = 1, .local_count = count - 1,
            .parameter_types = {TA_DYNAMIC}, .local_types = {TA_DYNAMIC, TA_DYNAMIC}};
        ir->function = &pair->function;
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
        uint32_t body = root;
        if (scenario == 3) {
            body = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
            ta_ir_attach(ir, root, body);
            ta_ir_attach(ir, body, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
                .variable = TA_DYNAMIC, .value = ta_test_local(ir, 2, TA_DYNAMIC)}));
        }
        for (uint32_t local = 1; local < 3; ++local) {
            if (scenario != 2 || local != 2)
                ta_ir_attach(ir, body, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = local,
                    .variable = TA_DYNAMIC, .value = ta_test_local(ir, 0, TA_DYNAMIC)}));
            ta_ir_attach(ir, body, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
                (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC})}));
            if (scenario == 1 && local == 2)
                ta_ir_attach(ir, body, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 1,
                    .variable = TA_DYNAMIC, .value = ta_test_local(ir, 0, TA_DYNAMIC)}));
            ta_ir_attach(ir, body, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = 0,
                .variable = TA_DYNAMIC, .value = ta_test_local(ir, local, TA_DYNAMIC)}));
        }
        if (scenario == 3)
            ta_ir_attach(ir, body, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = body,
                .condition = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0})}));
        ta_frame_live *live = ta_allocate(ir->arena, sizeof *live + count, _Alignof(ta_frame_live));
        if (live == NULL) return false;
        ta_zero(live, sizeof *live + count);
        live->count = count;
        size_t capacity = ir->arena->capacity;
        if (scenario == 5) {
            /* Find the mandatory plan's exact gap by binary search, not an allocation sweep.
             * Optional interval storage must decline without refusing that same plan. */
            size_t used = ir->arena->used, low = used, high = capacity;
            while (low < high) {
                size_t middle = low + (high - low) / 2;
                ir->arena->capacity = middle;
                ir->arena->used = used;
                ta_continuation_plan probe = {0};
                if (ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &probe})) high = middle;
                else low = middle + 1;
            }
            ir->arena->capacity = low;
            ir->arena->used = used;
        }
        ta_continuation_plan plan = {0};
        bool checked = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root,
            &(ta_ir_continuation_outputs){.plan = &plan, .live = live}) &&
            live->locals[1] && live->locals[2] && (live->intervals != NULL) == (scenario < 4);
        ir->arena->capacity = capacity;
        if (checked && scenario < 4) {
            ta_frame_interval first = live->intervals[1], second = live->intervals[2];
            bool disjoint = first.last < second.first || second.last < first.first;
            checked = disjoint == (scenario == 0);
        }
        if (!checked) fprintf(stderr, "ir-test: saved-local graph intervals scenario %u failed\n", scenario);
        passed &= checked;
        ta_ir_end(ir);
    }
    return passed;
}

/* These are operational plans, not a second listing of structured tree nodes. In particular,
 * ordinary arithmetic and calls share a structural leader; selection decides resume entries. */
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
            .result = TA_NUMBER},
        {.kind = TA_IR_BINARY, .height = 2, .pops = 2, .arguments = number_arguments,
            .result = TA_NUMBER},
        {.kind = TA_IR_RETURN, .height = 1, .pops = 1, .arguments = number_arguments, .result = TA_VOID}
    };
    ta_continuation_plan plan = {0}, expected = {.count = 7, .maximum = 3, .steps = steps};
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    bool joined_passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    bool table_passed = ta_ir_verify(ir, done) && ta_ir_continuations(ir, done, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    bool passed = ta_ir_verify(ir, root) && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) &&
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
    ta_frame_live live = {0};
    ta_ir_continuation_outputs outputs = {.plan = &plan, .live = &live};
    bool passed = !ta_ir_continuations(ir, root, &outputs) && ir->arena->used == used &&
        plan.count == 0 && plan.maximum == 0 && plan.steps == NULL && outputs.live == &live;
    /* A nonempty but insufficient gap must also leave both outputs untouched. */
    ir->arena->capacity = used + sizeof(ta_continuation_step);
    passed &= !ta_ir_continuations(ir, root, &outputs) && ir->arena->used == used &&
        plan.count == 0 && plan.maximum == 0 && plan.steps == NULL && outputs.live == &live;
    ir->arena->capacity = capacity;
    ta_ir_end(ir);

    /* With space, the same fragment is exactly one operational step, not an implicit return. */
    ta_test_begin(pair);
    ir = &pair->ir;
    root = ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 1});
    plan = (ta_continuation_plan){0};
    passed &= ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &plan}) && plan.count == 1 && plan.maximum == 1 &&
        plan.steps[0].kind == TA_IR_F64_CONST && plan.steps[0].node == root &&
        plan.steps[0].height == 0 && plan.steps[0].pops == 0 && plan.steps[0].result == TA_NUMBER &&
        plan.steps[0].leader && !plan.steps[0].suspend;
    if (!passed) fprintf(stderr, "ir-test: continuation arena refusal or fragment boundary failed\n");
    ta_ir_end(ir);
    return passed;
}

/* Missing whole-function facts, a short frame record and an out-of-range tree local all
 * decline optional liveness, not the mandatory continuation plan. */
static bool ta_test_continuation_fallback(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 3; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        pair->function = (ta_function){.parameter_count = scenario == 1 ? 1u : 0u,
            .parameter_types = {TA_NUMBER}};
        if (scenario != 0) ir->function = &pair->function;
        uint32_t root = ta_test_local(ir, 0, TA_NUMBER);
        ta_frame_live live = {0};
        ta_continuation_plan plan = {0};
        ta_ir_continuation_outputs outputs = {.plan = &plan, .live = &live};
        passed &= ta_ir_continuations(ir, root, &outputs) && outputs.live == NULL &&
            plan.count == 1 && plan.steps[0].kind == TA_IR_LOCAL_GET && plan.steps[0].node == root;
        ta_ir_end(ir);
    }

    /* An emission with no graph workspace fails as LIMIT and restores its pending pieces. */
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.generator = true, .result_type = TA_DYNAMIC};
    pair->tree.body.function = &pair->function;
    pair->tree.program.target = TA_TINYSCRIPT_TARGET_WASM;
    ir->function = &pair->function;
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    size_t capacity = ir->arena->capacity;
    /* Leave room for the durable records, but none for a graph. */
    ir->arena->capacity = ir->arena->used + sizeof(ta_frame_live) +
        sizeof(ta_continuation_piece) + 2 * _Alignof(uint64_t);
    passed &= ta_ir_prepare(ir, &root, false) && !ta_ir_emit_code(ir, &pair->tree.body, root) &&
        ir->failed && ir->exhausted && pair->tree.code.length == 0 &&
        pair->tree.body.pieces == NULL && pair->tree.body.frame_live == NULL;
    ir->arena->capacity = capacity;
    ta_ir_end(ir);
    if (!passed) fprintf(stderr, "ir-test: continuation optional facts or mandatory workspace failure failed\n");
    return passed;
}

/* Verification is independent of optimization and emission, and never mutates the machine. */
static bool ta_test_verification(ta_test_pair *pair)
{
    bool passed = true;
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    uint32_t root = ta_test_control_tree(ir);
    passed &= ta_ir_prepare(ir, &root, false) && ta_ir_verify(ir, root);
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

/* Known-count dispatch remains semantic through planning. Both WASM selectors use
 * compact entries for zero through three arguments, with the source mark on the call. */
static bool ta_test_dispatch_selection(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t supplied = 0; supplied <= 4; ++supplied)
        for (uint32_t continuation = 0; continuation < 3; ++continuation) {
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            pair->tree.program.arity = pair->hand.program.arity = 4;
            ir->program = &pair->tree.program;
            pair->function = (ta_function){.result_type = TA_DYNAMIC};
            if (continuation) pair->tree.body.function = &pair->function;
            uint32_t arguments[6];
            for (uint32_t lane = 0; lane < supplied + 2; ++lane) {
                arguments[lane] = ta_test_local(ir, lane, TA_DYNAMIC);
                ta_index_instruction(&pair->hand.body.writer, TA_OP_LOCAL_GET, lane);
            }
            uint32_t root = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .site = TA_TEST_SITE,
                .arguments = {arguments, supplied + 2}});
            uint32_t semantic_count = ir->count;
            passed &= ta_ir_prepare(ir, &root, false) && ta_ir_verify(ir, root) && ir->count == semantic_count;
            bool compact = supplied < TA_COMPACT_ARITIES && supplied < pair->tree.program.arity;
            uint32_t width = compact ? supplied : pair->tree.program.arity;
            uint32_t target = compact ? TA_CALL_DISPATCH + 1u + supplied : TA_CALL_DISPATCH;
            for (uint32_t lane = supplied; lane < width; ++lane) {
                ta_write_byte(&pair->hand.body.writer, TA_OP_I64_CONST);
                ta_write_signed64(&pair->hand.body.writer, ta_tag_prefix(TA_VOID));
            }
            ta_integer(&pair->hand.body.writer, supplied);
            passed &= ta_mark_token(&pair->hand.body, TA_TEST_SITE - 1) &&
                ta_definition_call(&pair->hand.body, target, false);
            if (!continuation) {
                passed &= ta_test_same("compact dispatch", pair, root);
                const ta_position_site *position = pair->tree.program.positions;
                /* No ordinal slots remain for padding the compact path never emits. */
                passed &= position != NULL && position->ordinal == width + 3u &&
                    pair->tree.body.wasm_ordinal == width + 4u;
                continue;
            }
            if (continuation == 2) {
                pair->function.parameter_count = 6;
                for (uint32_t lane = 0; lane < 6; ++lane) pair->function.parameter_types[lane] = TA_DYNAMIC;
                pair->tree.program.target = TA_TINYSCRIPT_TARGET_BYTECODE;
                pair->tree.body.writer.output = NULL;
                bool emitted = ta_ir_emit_bc(ir, &pair->tree.body, root);
                passed &= emitted;
                if (emitted) {
                    /* This small payload has eight single-byte header fields, two 8-byte
                     * operations and exactly the supplied operand registers, with no constants. */
                    ta_bytes payload = pair->function.bc_code;
                    bool sized = payload.length == 8 + 16 + supplied + 2;
                    passed &= sized;
                    if (sized) {
                        passed &= payload.data[0] < 128 && payload.data[1] == 0 && payload.data[2] == 2 &&
                            payload.data[3] == supplied + 2 && payload.data[4] == 0 && payload.data[5] == 0 &&
                            payload.data[6] < 128 && payload.data[7] == 0;
                        passed &= payload.data[8] == TA_BC_DISPATCH_CALL && payload.data[9] == 8 &&
                            payload.data[11] == supplied; /* Unchanged physical-frame fuel, semantic count. */
                    }
                    passed &= pair->tree.program.bc_calls != NULL &&
                        pair->tree.program.bc_calls->function == TA_CALL_DISPATCH && ir->count == semantic_count;
                }
                ta_ir_end(ir);
                continue;
            }
            ta_continuation_piece piece = {0};
            bool planned = ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan});
            passed &= planned;
            if (planned) {
                const ta_continuation_step *call = &piece.plan.steps[piece.plan.count - 1];
                passed &= piece.plan.maximum == supplied + 2 && call->height == supplied + 2 &&
                    call->pops == supplied + 2 && call->index == TA_CALL_DISPATCH && call->node == root;
                passed &= ta_ir_select_continuation(ir, &pair->tree.body, &piece);
                passed &= ir->count == semantic_count && pair->tree.code.length == pair->hand.code.length &&
                    memcmp(pair->tree.code.data, pair->hand.code.data, pair->hand.code.length) == 0;
                passed &= ta_test_lists("selected dispatch", pair, ta_test_calls) &&
                    ta_test_lists("selected dispatch", pair, ta_test_marks);
                const ta_position_site *position = pair->tree.program.positions;
                passed &= position != NULL && position->ordinal == width + 3u &&
                    pair->tree.body.wasm_ordinal == width + 4u;
                /* All padding belongs to the call's leaf; no synthetic plan steps. */
                passed &= piece.plan.count == supplied + 3 && piece.selected[piece.plan.count - 1].code.length >= 5;
            }
            ta_ir_end(ir);
        }
    /* A hidden naming key is a semantic operand, not a supplied argument. Compare both
     * selectors against the former explicit frame, including pooled constants after a
     * temporary key, source-less calls, wider frames and continuation stack effects. */
    static const uint32_t widths[] = {1, 3, 16};
    for (uint32_t width = 0; width < sizeof widths / sizeof widths[0]; ++width)
        for (uint32_t mode = 0; mode < 3; ++mode)
            for (uint32_t pressure = 0; pressure < 2; ++pressure)
                for (uint32_t marked = 0; marked < 2; ++marked) {
                    ta_test_begin(pair);
                    uint32_t arity = widths[width], site = marked ? TA_TEST_SITE : 0;
                    ta_ir *semantic = &pair->ir;
                    ta_ir physical;
                    ta_ir_begin(&physical, &pair->hand.arena);
                    pair->tree.program.arity = pair->hand.program.arity = arity;
                    semantic->program = &pair->tree.program;
                    physical.program = &pair->hand.program;
                    pair->function = (ta_function){.parameter_count = 3, .result_type = TA_DYNAMIC,
                        .local_count = pressure ? 221 : 0};
                    for (uint32_t lane = 0; lane < 3; ++lane) pair->function.parameter_types[lane] = TA_DYNAMIC;
                    for (uint32_t local = 0; local < pair->function.local_count; ++local)
                        pair->function.local_types[local] = TA_DYNAMIC;
                    ta_function former = pair->function;
                    pair->tree.body.function = &pair->function;
                    pair->hand.body.function = &former;
                    pair->tree.program.functions = &pair->function;
                    pair->hand.program.functions = &former;
                    pair->tree.program.function_count = pair->hand.program.function_count = 1;
                    uint32_t arguments[3], frame[TA_MAX_OPERANDS + 3];
                    for (uint32_t lane = 0; lane < 3; ++lane) {
                        arguments[lane] = ta_test_local(semantic, lane, TA_DYNAMIC);
                        frame[lane] = ta_test_local(&physical, lane, TA_DYNAMIC);
                    }
                    if (pressure) {
                        arguments[2] = ta_ir_binary(semantic, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_OR,
                            .type = TA_DYNAMIC, .left = arguments[2], .right = ta_test_local(semantic, 2, TA_DYNAMIC)});
                        frame[2] = ta_ir_binary(&physical, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_OR,
                            .type = TA_DYNAMIC, .left = frame[2], .right = ta_test_local(&physical, 2, TA_DYNAMIC)});
                    }
                    for (uint32_t lane = 1; lane < arity; ++lane)
                        frame[2 + lane] = ta_ir_i64_const(&physical, (ta_ir_i64_const_fields){
                            .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
                    frame[2 + arity] = ta_ir_i32_const(&physical, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN});
                    uint32_t root = ta_ir_call_definition(semantic, (ta_ir_call_definition_fields){
                        .definition = TA_CALL_DISPATCH, .frame = TA_IR_CALL_NAMED_INITIALIZER,
                        .type = TA_DYNAMIC, .site = site, .arguments = {arguments, 3}});
                    uint32_t old_root = ta_ir_call_definition(&physical, (ta_ir_call_definition_fields){
                        .definition = TA_CALL_DISPATCH, .frame = TA_IR_CALL_FRAME,
                        .type = TA_DYNAMIC, .site = site, .arguments = {frame, arity + 3}});
                    /* Allocated but disconnected calls must not contribute sizing facts. */
                    uint32_t disconnected[3];
                    for (uint32_t lane = 0; lane < 3; ++lane)
                        disconnected[lane] = ta_test_local(semantic, lane, TA_DYNAMIC);
                    passed &= ta_ir_call_definition(semantic, (ta_ir_call_definition_fields){
                        .definition = TA_CALL_DISPATCH, .frame = TA_IR_CALL_NAMED_INITIALIZER,
                        .type = TA_DYNAMIC, .arguments = {disconnected, 3}}) != 0;
                    uint32_t semantic_count = semantic->count;
                    passed &= ta_ir_prepare(semantic, &root, false) && ta_ir_verify(semantic, root) &&
                        ta_ir_prepare(&physical, &old_root, false) && ta_ir_verify(&physical, old_root) &&
                        semantic->count == semantic_count && semantic->named_initializers == 1 && physical.named_initializers == 0;
                    if (mode == 2) {
                        pair->tree.program.target = pair->hand.program.target = TA_TINYSCRIPT_TARGET_BYTECODE;
                        pair->tree.body.writer.output = pair->hand.body.writer.output = NULL;
                        bool emitted = ta_ir_emit_bc(semantic, &pair->tree.body, root) &&
                            ta_ir_emit_bc(&physical, &pair->hand.body, old_root);
                        passed &= emitted;
                        if (emitted) {
                            passed &= pair->function.bc_code.length == former.bc_code.length &&
                                memcmp(pair->function.bc_code.data, former.bc_code.data, former.bc_code.length) == 0;
                            const ta_bc_call_site *call = pair->tree.program.bc_calls;
                            bool found = call != NULL && call->op_offset >= 6 &&
                                call->op_offset < pair->function.bc_code.length;
                            passed &= found;
                            if (found) {
                                passed &= call->function == TA_CALL_DISPATCH &&
                                    pair->function.bc_code.data[call->op_offset - 6] == TA_BC_CALL_GUEST &&
                                    pair->function.bc_code.data[call->op_offset - 5] == arity + 5;
                                passed &= pair->hand.program.bc_calls != NULL &&
                                    call->op_offset == pair->hand.program.bc_calls->op_offset;
                            }
                            const ta_bc_position_site *position = pair->tree.program.bc_positions;
                            const ta_bc_position_site *old_position = pair->hand.program.bc_positions;
                            if (marked)
                                passed &= position != NULL && old_position != NULL && position->rpc == old_position->rpc &&
                                    position->source == old_position->source && position->offset == old_position->offset;
                            else passed &= position == NULL && old_position == NULL;
                        }
                    } else {
                        passed &= ta_ir_emit(&physical, &pair->hand.body, old_root);
                        if (mode == 0) {
                            passed &= ta_ir_emit(semantic, &pair->tree.body, root);
                        } else {
                            ta_continuation_piece piece = {0};
                            bool planned = ta_ir_continuations(semantic, root,
                                &(ta_ir_continuation_outputs){.plan = &piece.plan});
                            passed &= planned;
                            if (planned) {
                                const ta_continuation_step *call = &piece.plan.steps[piece.plan.count - 1];
                                passed &= call->pops == 3 && call->height == 3 && call->index == TA_CALL_DISPATCH &&
                                    call->node == root && piece.plan.maximum == (pressure ? 4u : 3u) &&
                                    piece.plan.count == (pressure ? 6u : 4u);
                                passed &= ta_ir_select_continuation(semantic, &pair->tree.body, &piece);
                            }
                        }
                        passed &= pair->tree.code.length == pair->hand.code.length &&
                            memcmp(pair->tree.code.data, pair->hand.code.data, pair->hand.code.length) == 0 &&
                            pair->tree.body.wasm_ordinal == pair->hand.body.wasm_ordinal;
                        passed &= ta_test_lists("named initializer", pair, ta_test_calls) &&
                            ta_test_lists("named initializer", pair, ta_test_marks);
                        if (marked) {
                            const ta_position_site *position = pair->tree.program.positions;
                            const ta_position_site *old_position = pair->hand.program.positions;
                            passed &= position != NULL && old_position != NULL && position->ordinal == old_position->ordinal;
                        }
                    }
                    passed &= semantic->count == semantic_count;
                    uint32_t without_call = ta_test_local(semantic, 0, TA_DYNAMIC);
                    passed &= ta_ir_prepare(semantic, &without_call, false) &&
                        semantic->named_initializers == 0 && semantic->code_needs == 0;
                    ta_ir_end(&physical);
                    ta_ir_end(semantic);
                }
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    ir->program = &pair->tree.program;
    uint32_t root = ta_ir_dispatch_none(ir, (ta_ir_dispatch_none_parameters){.receiver = 0, .method = 1});
    passed &= ta_ir_verify(ir, root) && ir->nodes[ir->nodes[root].first].next == ir->nodes[root].last;
    ir->nodes[root].bits = TA_IR_CALL_FRAME; /* A runtime-count frame cannot omit the physical lanes and count. */
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[root].bits = TA_IR_CALL_NAMED_INITIALIZER;
    passed &= !ta_ir_verify(ir, root); /* A named initializer must retain its key. */
    ta_ir_attach(ir, root, ta_test_local(ir, 2, TA_DYNAMIC));
    passed &= ta_ir_verify(ir, root);
    pair->tree.program.arity = 0;
    passed &= !ta_ir_verify(ir, root); /* Its hidden key needs a lane, even with zero supplied. */
    pair->tree.program.arity = 3;
    ta_ir_attach(ir, root, ta_test_local(ir, 3, TA_DYNAMIC));
    passed &= !ta_ir_verify(ir, root); /* The naming key is not an ordinary supplied list. */
    ir->nodes[root].bits = TA_IR_CALL_NAMED_INITIALIZER + 1u;
    passed &= !ta_ir_verify(ir, root);
    ir->nodes[root].bits = TA_IR_CALL_ARGUMENTS;
    pair->tree.program.arity = 0;
    passed &= !ta_ir_verify(ir, root); /* A known call may not exceed the frame width. */
    ta_ir_end(ir);
    if (!passed) fprintf(stderr, "ir-test: compact dispatch selection failed\n");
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
        pair->tree.program.functions = &pair->function;
        pair->tree.program.function_count = 1;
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

/* Every body initially selects ordinary engine code and physical positions.
 * Linked recursion planning chooses which retained machine plans need rewriting. */
static bool ta_test_source_ordinals(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t suspended = 0; suspended < 3; ++suspended) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        ta_body *body = &pair->tree.body;
        pair->function = (ta_function){.async = suspended == 2, .result_type = TA_VOID,
            .generator = suspended == 0, .exported = suspended == 0};
        body->function = &pair->function;
        pair->tree.program.functions = &pair->function;
        pair->tree.program.function_count = 1;
        pair->tree.program.target = TA_TINYSCRIPT_TARGET_WASM;
        pair->tree.program.code = pair->tree.code;
        body->writer.output = &pair->tree.program.code;
        uint32_t first = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
            (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC, .site = 5})});
        uint32_t second = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
            (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC, .site = 6})});
        uint32_t root = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
            .condition = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN}),
            .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&first, 1}}),
            .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&second, 1}})});
        passed &= ta_mark_token(body, 0) && ta_mark_token(body, 1);
        const ta_position_site *initial = body->program->positions;
        passed &= initial != NULL && initial->previous == NULL && initial->offset == 0 && initial->ordinal == 0;
        passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit_code(ir, body, root);
        const ta_position_site *last = body->program->positions;
        passed &= body->wasm_ordinal == 8u && last != NULL &&
            last->offset == 5 && last->ordinal == 5u &&
            last->previous != NULL && last->previous->offset == 4 &&
            last->previous->ordinal == 2u && last->previous->previous == initial;
        ta_ir_end(ir);

        ta_ir_begin(ir, &pair->tree.arena);
        root = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_call_definition(ir,
            (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC, .site = 7})});
        ta_emission_mark mark = ta_mark_emission(body);
        passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit_code(ir, body, root) && ta_body_finish(body);
        ta_restore_emission(body, &mark);
        passed &= body->wasm_ordinal == mark.wasm_ordinal && body->program->positions == last &&
            body->pieces == mark.pieces && body->program->code.length == mark.code_length;
        passed &= ta_ir_emit_code(ir, body, root);
        last = body->program->positions;
        passed &= last != NULL && last->offset == 6 && last->ordinal == 8u;
        /* The same source token at a later instruction still contributes no new mark. */
        passed &= ta_mark_token(body, 6) && body->program->positions == last;
        passed &= ta_mark_token(body, 7) && ta_mark_token(body, 8);
        last = body->program->positions;
        passed &= last != NULL && last->offset == 7 && last->ordinal == 10u;
        passed &= ta_body_finish(body) && body->wasm_ordinal == 11u &&
            last->at == pair->function.code.data + pair->function.code.length - 1;
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: selected source ordinals, duplicates or rollback failed\n");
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
            pair->tree.program.bc_calls == NULL && pair->tree.program.bc_positions == NULL &&
            pair->tree.body.roots == NULL && pair->tree.program.root_bodies == NULL;
        passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
        passed &= ta_function_written(&pair->function);
        ta_emission_mark completed = ta_mark_emission(&pair->tree.body);
        passed &= ta_ir_emit_code(ir, &pair->tree.body, root) && ta_body_finish(&pair->tree.body);
        ta_restore_emission(&pair->tree.body, &completed);
        passed &= ta_function_written(&pair->function) &&
            pair->function.code.data == completed.code.data && pair->function.code.length == completed.code.length &&
            pair->function.bc_code.data == completed.bc_code.data && pair->function.bc_code.length == completed.bc_code.length &&
            pair->tree.body.roots == completed.roots && pair->tree.program.root_bodies == completed.root_bodies;
        if (targets[target] == TA_TINYSCRIPT_TARGET_WASM) {
            ta_image image = {.functions = &pair->function, .count = 1, .root_bodies = pair->tree.program.root_bodies};
            ta_shadow_module module = {.image = &image};
            passed &= ta_shadow_roots(&module, &pair->hand.arena) && module.roots[0] != NULL &&
                module.roots[0]->code.data == pair->function.code.data &&
                module.roots[0]->code.length == pair->function.code.length &&
                completed.frame_liveness != NULL && pair->tree.program.frame_liveness == completed.frame_liveness &&
                completed.frame_liveness->code.data == pair->function.code.data &&
                completed.frame_liveness->code.length == pair->function.code.length &&
                completed.frame_liveness->pieces != NULL && pair->tree.body.pieces == completed.pieces &&
                pair->tree.body.frame_live == completed.frame_live;
        }
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: emission transaction failed\n");
    return passed;
}

/* Preparation collects symbolic facts without publishing them. Actual shared emission publishes
 * each successful piece, including suspending WebAssembly; failures and rollback publish nothing. */
static bool ta_test_code_needs(ta_test_pair *pair)
{
    bool passed = true;
    static const uint8_t expected[] = {0, TA_CODE_NEEDS_DISPATCH, TA_CODE_NEEDS_CONSTRUCT, TA_CODE_NEEDS_DISPATCH};
    for (uint32_t mode = 0; mode < 3; ++mode)
        for (uint32_t scenario = 0; scenario < 4; ++scenario)
            for (uint32_t optimize = 0; optimize < 2; ++optimize)
                for (uint32_t dead = 0; dead < 2; ++dead) {
                    ta_test_begin(pair);
                    ta_ir *ir = &pair->ir;
                    ta_program *program = &pair->tree.program;
                    ta_body *body = &pair->tree.body;
                    pair->function = (ta_function){.result_type = TA_DYNAMIC, .async = mode == 2};
                    body->function = &pair->function;
                    body->place = NULL;
                    program->target = mode == 0 ? TA_TINYSCRIPT_TARGET_BYTECODE : TA_TINYSCRIPT_TARGET_WASM;
                    program->arity = scenario == 1 ? 4 : 0;
                    program->code = pair->tree.code;
                    program->functions = &pair->function;
                    program->function_count = 1;
                    body->writer.output = mode == 0 ? NULL : &program->code;
                    ir->result = TA_DYNAMIC;
                    ir->program = program;
                    ir->function = &pair->function;
                    uint32_t call;
                    if (scenario == 3) {
                        uint8_t signature = ta_intrinsics[TA_INTRINSIC_CALL_UNARY].type;
                        call = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                            .intrinsic = TA_INTRINSIC_CALL_UNARY, .type = TA_DYNAMIC});
                        for (uint32_t i = 0; i < ta_signatures[signature].count; ++i)
                            ta_ir_attach(ir, call, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                                .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}));
                    } else {
                        call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                            .definition = scenario == 0 ? 0 : scenario == 1 ? TA_CALL_DISPATCH : UINT32_MAX,
                            .type = TA_DYNAMIC});
                        if (scenario != 0) {
                            for (uint32_t i = 0; i < 2; ++i)
                                ta_ir_attach(ir, call, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                                    .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}));
                            /* Known-count dispatch has only semantic operands; construction keeps
                             * the physical frame's final count lane. */
                            if (scenario == 2)
                                ta_ir_attach(ir, call, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0}));
                        }
                    }
                    uint32_t root = ta_ir_return(ir, (ta_ir_return_fields){.value = call});
                    if (dead) {
                        uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){0});
                        ta_ir_attach(ir, then, root);
                        root = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
                            .condition = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0}),
                            .consequent = then});
                        uint32_t steps[] = {root, ta_ir_return(ir, (ta_ir_return_fields){
                            .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                                .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})})};
                        root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {steps, 2}});
                    }
                    bool prepared = ta_ir_prepare(ir, &root, optimize != 0);
                    uint8_t needed = dead && optimize ? 0 : expected[scenario];
                    passed &= prepared && ir->code_needs == needed && program->code_needs == 0 && ta_ir_verify(ir, root);
                    if (prepared) {
                        ta_emission_mark mark = ta_mark_emission(body);
                        size_t capacity = pair->tree.arena.capacity, code_capacity = program->code.capacity;
                        if (mode == 0) pair->tree.arena.capacity = pair->tree.arena.used;
                        else program->code.capacity = 1;
                        passed &= !ta_ir_emit_code(ir, body, root) && program->code_needs == 0 && ir->code_needs == needed;
                        pair->tree.arena.capacity = capacity;
                        program->code.capacity = code_capacity;
                        ta_restore_emission(body, &mark);
                        ir->failed = ir->exhausted = body->writer.failed = false;
                    }
                    /* Retry once with no prior facts, once preserving an independent requirement. */
                    for (uint32_t retry = 0; prepared && retry < 2; ++retry) {
                        uint8_t prior = retry == 0 ? 0 : TA_CODE_NEEDS_DISPATCH;
                        program->code_needs = prior;
                        ta_emission_mark mark = ta_mark_emission(body);
                        bool emitted = ta_ir_emit_code(ir, body, root);
                        passed &= !emitted || program->code_needs == (uint8_t)(prior | needed);
                        if (emitted && mode == 2) emitted = ta_ir_emit_code(ir, body, root);
                        emitted = emitted && ta_body_finish(body);
                        if (!emitted || program->code_needs != (uint8_t)(prior | needed)) {
                            fprintf(stderr, "ir-test: code requirements mode %u scenario %u optimize %u dead %u retry %u: emitted %u needs %u expected %u\n",
                                mode, scenario, optimize, dead, retry, (unsigned)emitted,
                                program->code_needs, (unsigned)(prior | needed));
                            passed = false;
                        }
                        if (emitted && needed && scenario != 3)
                            passed &= mode == 0 ? program->bc_calls != NULL : program->calls != NULL;
                        if (emitted && needed && scenario == 1 && mode != 0)
                            passed &= program->calls != NULL && program->calls->function == TA_CALL_DISPATCH + 1u;
                        ta_restore_emission(body, &mark);
                        passed &= program->code_needs == prior && program->intrinsic_count == 0 &&
                            program->calls == NULL && program->bc_calls == NULL && !ta_function_written(&pair->function) &&
                            body->pieces == NULL && body->frame_live == NULL && program->frame_liveness == NULL;
                        /* No rolled-back compact call may leave an adapter or an import behind. */
                        if (scenario == 1 && mode != 0)
                            passed &= ta_build_compact_dispatch(program) && program->function_count == 1 &&
                                program->intrinsic_count == 0;
                    }
                    if (prepared && !dead) {
                        /* The independent verifier must still inspect a previously prepared tree.
                         * A failed new preparation clears cached needs, not the program's union. */
                        ir->nodes[root].first = 0;
                        passed &= !ta_ir_verify(ir, root) && ir->code_needs == needed;
                        passed &= !ta_ir_prepare(ir, &root, false) && ir->code_needs == 0 &&
                            program->code_needs == TA_CODE_NEEDS_DISPATCH;
                    }
                    ta_ir_end(ir);
                }
    if (!passed) fprintf(stderr, "ir-test: symbolic code requirements failed\n");
    return passed;
}

/* Dispatch construction consumes symbolic facts, not target artifacts. Descriptor-driven entries
 * and the need for a construction driver remain independent. */
static bool ta_test_dispatch_needs(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t target = 0; target < 2; ++target)
        for (uint32_t scenario = 0; scenario < 4; ++scenario) {
            ta_test_reset(&pair->tree);
            ta_program *program = &pair->tree.program;
            program->target = target == 0 ? TA_TINYSCRIPT_TARGET_BYTECODE : TA_TINYSCRIPT_TARGET_WASM;
            program->code = pair->tree.code;
            program->arity = 0;
            program->needs_descriptors = scenario == 1;
            program->code_needs = scenario == 2 ? TA_CODE_NEEDS_DISPATCH : scenario == 3 ? TA_CODE_NEEDS_CONSTRUCT : 0;
            ta_call_site wasm = {.function = UINT32_MAX};
            ta_bc_call_site bytecode = {.function = UINT32_MAX};
            if (scenario == 0) {
                program->intrinsic_slots[TA_INTRINSIC_CALL_UNARY] = 1;
                program->calls = &wasm;
                program->bc_calls = &bytecode;
            }
            bool built = ta_build_dispatch(NULL, NULL, program);
            passed &= built && program->function_count == (scenario == 0 ? 0u : scenario == 3 ? 2u : 1u);
            if (scenario == 3) passed &= program->construct == 1;
        }
    if (!passed) fprintf(stderr, "ir-test: dispatch requirements failed\n");
    return passed;
}

/* Exercise the raw selector and shadow-root pass directly; compiled-activation selection is
 * covered above. The local is read only before the call, so it needs a slot only if the late
 * collecting edge marks its loop. */
static bool ta_test_ordinary_roots(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    ta_body *body = &pair->tree.body;
    ta_program *program = &pair->tree.program;
    pair->function = (ta_function){.local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC};
    body->function = &pair->function;
    program->target = TA_TINYSCRIPT_TARGET_WASM;
    program->functions = &pair->function;
    program->function_count = 1;
    ir->program = program;
    uint32_t root = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_DYNAMIC,
        .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 7, .type = TA_DYNAMIC})});
    bool passed = ta_ir_prepare(ir, &root, false) && ta_ir_emit(ir, body, root);
    const ta_root_selection *first_piece = body->roots;
    ta_ir_end(ir);
    size_t capacity = pair->tree.arena.capacity, written = pair->tree.code.length;
    pair->tree.arena.capacity = pair->tree.arena.used;
    passed &= !ta_wasm_body_finish(body) && body->roots == first_piece && program->root_bodies == NULL &&
        pair->tree.code.length == written;
    pair->tree.arena.capacity = capacity;
    ta_ir_begin(ir, &pair->tree.arena);
    ir->program = program;
    uint32_t loop = ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC});
    uint32_t sum = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_ADD,
        .left = ta_test_local(ir, 0, TA_DYNAMIC), .right = call});
    ta_ir_attach(ir, loop, ta_ir_drop(ir, (ta_ir_drop_fields){.value = sum}));
    root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
    ta_ir_attach(ir, root, loop);
    ta_ir_attach(ir, root, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC}));
    passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit(ir, body, root) && ta_wasm_body_finish(body);
    ta_ir_end(ir);
    ta_image image = {.root_bodies = program->root_bodies, .functions = &pair->function, .count = 1};
    bool collects = false;
    ta_shadow_module module = {.image = &image, .globals_global = 1, .may_collect = &collects};
    passed &= ta_shadow_roots(&module, &pair->hand.arena);
    const ta_root_selection *selection = module.roots != NULL && module.roots[0] != NULL ? &module.roots[0]->selection : NULL;
    passed &= first_piece != NULL && selection != NULL && body->roots == NULL;
    if (selection == NULL) return false;
    passed &= selection->call_count == 1 && !selection->calls->runtime &&
        selection->calls->pending != NULL && selection->calls->pending->depth == 0 &&
        *selection->calls->resolved == UINT32_MAX;
    passed &= (ta_wasm_link(program) == TA_WASM_LINKED) && *selection->calls->resolved == 0;
    ta_shadow_output output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena};
    passed &= ta_shadow_rewrite(&module, 0, &output) && !output.rewritten && pair->hand.code.length == 0;
    collects = true;
    passed &= ta_shadow_rewrite(&module, 0, &output) && output.rewritten;
    /* One local and one pending operand: 16 bytes, with frame address in local 1. */
    static const uint8_t prefix[] = {TA_OP_GLOBAL_GET, 1, TA_OP_I32_LOAD, 2, 0, TA_OP_LOCAL_SET, 1,
        TA_OP_GLOBAL_GET, 1, TA_OP_I32_LOAD, 2, 4, TA_OP_LOCAL_SET, 5,
        TA_OP_GLOBAL_GET, 1, TA_OP_LOCAL_GET, 1, TA_OP_I32_CONST, 16, TA_OP_I32_ADD, TA_OP_I32_STORE, 2, 0};
    passed &= pair->hand.code.length >= sizeof prefix && memcmp(pair->hand.code.data, prefix, sizeof prefix) == 0;
    /* Exhausting placement scratch refuses without consuming it or touching the selection. */
    size_t saved = pair->hand.arena.capacity, mark = pair->hand.arena.used;
    pair->hand.arena.capacity = pair->hand.arena.used;
    passed &= !ta_shadow_rewrite(&module, 0, &output) && pair->hand.arena.used == mark &&
        &module.roots[0]->selection == selection;
    pair->hand.arena.capacity = saved;
    if (!passed) fprintf(stderr, "ir-test: ordinary selected roots failed\n");
    return passed;
}

/* Restore and fresh-entry clear use constant-length bulk instructions, even at
 * the largest legal width. The resume global is cleared only after the copy,
 * before restoring the position and handlers; the fill precedes fresh headers. */
static bool ta_test_resume_bulk_copy(ta_test_pair *pair)
{
    static const uint32_t widths[] = {TA_SUSPEND_HEADER, TA_SUSPEND_HEADER + 17, TA_MAX_LOCALS};
    bool passed = true;
    size_t smallest = 0, smallest_bytes = 0, smallest_slots = 0;
    for (uint32_t index = 0; index < sizeof widths / sizeof widths[0]; ++index) {
        ta_test_begin(pair);
        static const uint8_t code[] = {TA_OP_END};
        ta_function function = {.code = {code, sizeof code}, .result_type = TA_VOID};
        ta_continuation_piece piece = {.plan = {.maximum = widths[index] - TA_SUSPEND_HEADER}};
        ta_frame_live live = {.code = function.code, .pieces = &piece};
        ta_image image = {.functions = &function, .count = 1, .frame_liveness = &live};
        ta_shadow_module module = {.image = &image, .globals_global = 1};
        ta_suspend_output output = {.output = {.output = &pair->tree.body.writer, .arena = &pair->tree.arena},
            .resume_global = 2, .helper_slot = 3, .helper_type = 4};
        bool rewritten = ta_suspend_rewrite(&module, &function, &output);
        ta_writer *writer = &pair->hand.body.writer;
        static const uint8_t entry[] = {TA_OP_GLOBAL_GET, 1, TA_OP_I32_CONST, 0, TA_OP_I32_STORE, 2, 4,
            TA_OP_GLOBAL_GET, 1, TA_OP_I32_LOAD, 2, 0, TA_OP_LOCAL_SET, 0,
            TA_OP_GLOBAL_GET, 1, TA_OP_LOCAL_GET, 0, TA_OP_I32_CONST};
        ta_write(writer, (ta_bytes){entry, sizeof entry});
        ta_write_signed(writer, (int32_t)(8 * widths[index]));
        size_t byte_width = pair->hand.code.length - sizeof entry;
        static const uint8_t before[] = {TA_OP_I32_ADD, TA_OP_I32_STORE, 2, 0,
            TA_OP_GLOBAL_GET, 2, TA_OP_I32_CONST, 0x7f, TA_OP_I32_NE,
            TA_OP_GLOBAL_GET, 2, TA_OP_I32_EQZ, TA_OP_I32_EQZ, TA_OP_I32_AND, TA_OP_IF, TA_VOID,
            TA_OP_LOCAL_GET, 0, TA_OP_GLOBAL_GET, 2, TA_OP_I32_CONST};
        ta_write(writer, (ta_bytes){before, sizeof before});
        ta_write_signed(writer, (int32_t)(8 * widths[index]));
        static const uint8_t restore[] = {TA_OP_BULK_MEMORY, TA_MEMORY_COPY, 0, 0,
            TA_OP_I32_CONST, 0, TA_OP_GLOBAL_SET, 2,
            TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_RESULT};
        ta_write(writer, (ta_bytes){restore, sizeof restore});
        bool checked = rewritten && output.width == widths[index] && output.output.rewritten &&
            !writer->failed && pair->tree.code.length >= pair->hand.code.length &&
            memcmp(pair->tree.code.data, pair->hand.code.data, pair->hand.code.length) == 0;
        pair->hand.code.length = 0;
        static const uint8_t fresh[] = {TA_OP_ELSE, TA_OP_I32_CONST, 0, TA_OP_GLOBAL_SET, 2, TA_OP_LOCAL_GET, 0,
            TA_OP_I32_CONST, 0, TA_OP_I32_CONST};
        ta_write(writer, (ta_bytes){fresh, sizeof fresh});
        ta_write_signed(writer, (int32_t)(8 * widths[index]));
        static const uint8_t clear[] = {TA_OP_BULK_MEMORY, TA_MEMORY_FILL, 0,
            TA_OP_LOCAL_GET, 0, TA_OP_I64_CONST, 0, TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_FUNCTION};
        ta_write(writer, (ta_bytes){clear, sizeof clear});
        uint32_t fills = 0;
        for (size_t offset = 0; offset + pair->hand.code.length <= pair->tree.code.length; ++offset)
            if (memcmp(pair->tree.code.data + offset, pair->hand.code.data, pair->hand.code.length) == 0) ++fills;
        checked &= !writer->failed && fills == 1;
        pair->hand.code.length = 0;
        ta_write_signed(writer, (int32_t)widths[index]);
        if (index == 0) {
            smallest = pair->tree.code.length;
            smallest_bytes = byte_width;
            smallest_slots = pair->hand.code.length;
        }
        /* Three pointer updates, copy and fill use bytes. With no outgoing
         * arguments, both width and argument offset hold the slot count. */
        checked &= pair->tree.code.length == smallest + 5 * (byte_width - smallest_bytes) +
            2 * (pair->hand.code.length - smallest_slots);
        if (!checked) fprintf(stderr, "ir-test: bulk resume copy at width %u failed\n", widths[index]);
        passed &= checked;
        ta_ir_end(&pair->ir);
    }
    return passed;
}

/* A call result assigned after collection needs no local root until another collecting call.
 * Unknown i64 bits remain unknown: these tests exercise liveness, not value classification. */
static bool ta_test_root_fresh_writes(ta_test_pair *pair)
{
    enum { FRESH, COLLECTED, NONCOLLECTING, JOIN, LOOP, PIECES, PENDING, STALE, ARMS, LANDING, SCENARIOS };
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        ta_body *body = &pair->tree.body;
        ta_program *program = &pair->tree.program;
        ta_function functions[2] = {
            {.local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC},
            {.result_type = TA_DYNAMIC}
        };
        body->function = functions;
        program->functions = functions;
        program->function_count = 2;
        program->target = TA_TINYSCRIPT_TARGET_WASM;
        ir->program = program;
        uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
        uint32_t assigned = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_DYNAMIC,
            .value = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC})});
        uint32_t region = root;
        if (scenario == JOIN || scenario == LOOP) {
            region = scenario == JOIN ? ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID}) :
                ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_VOID});
            ta_ir_attach(ir, root, region);
        }
        ta_ir_attach(ir, region, assigned);
        if (scenario == LOOP)
            ta_ir_attach(ir, region, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_test_local(ir, 0, TA_DYNAMIC)}));
        if (scenario == COLLECTED || scenario == NONCOLLECTING || scenario == LOOP || scenario == STALE || scenario == ARMS) {
            uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                .definition = scenario == NONCOLLECTING ? 1u : 0u, .type = TA_DYNAMIC});
            ta_ir_attach(ir, region, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
        }
        if (scenario == STALE) {
            ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_test_local(ir, 0, TA_DYNAMIC)}));
            ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_DYNAMIC,
                .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 7, .type = TA_DYNAMIC})}));
        }
        if (scenario == ARMS || scenario == LANDING) {
            uint32_t replacement = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_DYNAMIC,
                .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 7, .type = TA_DYNAMIC})});
            if (scenario == ARMS) {
                uint32_t read = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_test_local(ir, 0, TA_DYNAMIC)});
                ta_ir_attach(ir, root, ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
                    .condition = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN}),
                    .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&replacement, 1}}),
                    .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {&read, 1}})}));
            } else {
                uint32_t caught = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
                uint32_t guarded = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = caught, .type = TA_VOID});
                ta_ir_attach(ir, caught, guarded);
                uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC});
                ta_ir_attach(ir, guarded, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
                ta_ir_attach(ir, guarded, replacement);
                ta_ir_attach(ir, caught, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC}));
                ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = caught}));
            }
        }
        if (scenario == PIECES) {
            ir->nodes[root].type = TA_VOID;
            passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit(ir, body, root);
            ta_ir_end(ir);
            ta_ir_begin(ir, &pair->tree.arena);
            ir->program = program;
            root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
        }
        uint32_t value = scenario == ARMS ? ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC}) :
            ta_test_local(ir, 0, TA_DYNAMIC);
        if (scenario == PENDING) {
            uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC});
            value = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_ADD, .left = value, .right = call});
        }
        ta_ir_attach(ir, root, value);
        passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit(ir, body, root) &&
            ta_wasm_body_finish(body) && (ta_wasm_link(program) == TA_WASM_LINKED);
        ta_ir_end(ir);
        bool collects[2] = {true, false};
        ta_image image = {.root_bodies = program->root_bodies, .functions = functions, .count = 2};
        ta_shadow_module module = {.image = &image, .globals_global = 1, .may_collect = collects};
        ta_shadow_output output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena};
        bool rewritten = true; /* Even a zero-root collecting body pays ordinary engine fuel. */
        bool checked = ta_shadow_roots(&module, &pair->hand.arena) && ta_shadow_rewrite(&module, 0, &output) &&
            output.rewritten == rewritten;
        if (rewritten && checked) {
            /* Live-root scenarios have exactly one slot, including PENDING's operand-only frame.
             * STALE must write both old and new local values, not leave the old root behind. */
            uint8_t prefix[] = {TA_OP_GLOBAL_GET, 1, TA_OP_I32_LOAD, 2, 0, TA_OP_LOCAL_SET, 1,
                TA_OP_GLOBAL_GET, 1, TA_OP_I32_LOAD, 2, 4, TA_OP_LOCAL_SET, 5,
                TA_OP_GLOBAL_GET, 1, TA_OP_LOCAL_GET, 1, TA_OP_I32_CONST, 8, TA_OP_I32_ADD, TA_OP_I32_STORE, 2, 0};
            if (scenario == FRESH || scenario == NONCOLLECTING) prefix[19] = 0;
            static const uint8_t local_store[] = {TA_OP_LOCAL_GET, 1, TA_OP_LOCAL_GET, 0, TA_OP_I64_STORE, 3, 0};
            checked &= pair->hand.code.length >= sizeof prefix && memcmp(pair->hand.code.data, prefix, sizeof prefix) == 0;
            uint32_t stores = 0;
            for (size_t at = 0; at + sizeof local_store <= pair->hand.code.length; ++at)
                if (memcmp(pair->hand.code.data + at, local_store, sizeof local_store) == 0) ++stores;
            checked &= stores == (scenario == PENDING || scenario == FRESH || scenario == NONCOLLECTING ? 0u :
                scenario == STALE || scenario == ARMS || scenario == LANDING ? 2u : 1u);
        }
        if (!checked) fprintf(stderr, "ir-test: fresh root write scenario %u failed\n", scenario);
        passed &= checked;
    }
    return passed;
}

/* Physical owners differ from source owners and survive function-table relocation. A stale newest
 * header cannot recover facts from an older matching body; superseded older headers cannot win. */
static bool ta_test_root_owners(ta_test_pair *pair)
{
    ta_test_begin(pair);
    ta_function functions[2] = {{0}, {.result_type = TA_DYNAMIC}};
    ta_body *body = &pair->tree.body;
    ta_program *program = &pair->tree.program;
    program->target = TA_TINYSCRIPT_TARGET_WASM;
    program->functions = functions;
    program->function_count = 2;
    body->owner = 0; /* A generic entry for source 0, or an adapter with no explicit source owner. */
    body->function = &functions[1];
    pair->ir.program = program;
    pair->ir.function = body->function;
    uint32_t root = ta_ir_i64_const(&pair->ir, (ta_ir_i64_const_fields){.i64 = 7, .type = TA_DYNAMIC});
    bool passed = ta_ir_prepare(&pair->ir, &root, false) && ta_ir_emit(&pair->ir, body, root);
    ta_ir_end(&pair->ir);
    size_t written = pair->tree.code.length, used = pair->tree.arena.used;
    const ta_root_selection *pending = body->roots;
    body->function = functions + 2;
    passed &= !ta_wasm_body_finish(body);
    body->function = NULL;
    passed &= !ta_wasm_body_finish(body);
    /* Aligned, but not at a function element's boundary; never dereferenced. */
    body->function = (ta_function *)(void *)((uint8_t *)(void *)functions + _Alignof(ta_function));
    passed &= !ta_wasm_body_finish(body);
    body->function = &pair->function; /* Not an element of program->functions. */
    passed &= !ta_wasm_body_finish(body);
    body->function = &functions[1];
    program->functions = NULL;
    passed &= !ta_wasm_body_finish(body);
    program->functions = functions;
    passed &= pending != NULL && body->roots == pending && program->root_bodies == NULL &&
        pair->tree.code.length == written && pair->tree.arena.used == used;
    passed &= ta_wasm_body_finish(body) && program->root_bodies != NULL && program->root_bodies->owner == 1 && body->owner == 0;
    if (program->root_bodies == NULL) return false;

    ta_function relocated[2] = {functions[0], functions[1]};
    ta_image image = {.functions = relocated, .count = 2, .root_bodies = program->root_bodies};
    ta_shadow_module module = {.image = &image};
    passed &= ta_shadow_roots(&module, &pair->hand.arena);
    if (module.roots == NULL) return false;
    passed &= module.roots[0] == NULL && module.roots[1] == program->root_bodies;
    ta_shadow_output output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena};
    passed &= !ta_shadow_rewrite(&module, 0, &output) && !ta_shadow_rewrite(&module, 2, &output) &&
        ta_shadow_rewrite(&module, 1, &output) && !output.rewritten && pair->hand.code.length == 0;

    /* Index allocation and malformed headers refuse atomically, preserving the existing map. */
    const ta_root_body *const *indexed = module.roots;
    size_t mark = pair->hand.arena.used, capacity = pair->hand.arena.capacity;
    pair->hand.arena.capacity = mark;
    passed &= !ta_shadow_roots(&module, &pair->hand.arena) && pair->hand.arena.used == mark && module.roots == indexed;
    pair->hand.arena.capacity = capacity;
    --relocated[1].code.length;
    passed &= !ta_shadow_roots(&module, &pair->hand.arena) && !ta_shadow_rewrite(&module, 1, &output) &&
        pair->hand.arena.used == mark && module.roots == indexed;
    ++relocated[1].code.length;
    ++relocated[1].code.data;
    passed &= !ta_shadow_roots(&module, &pair->hand.arena) && !ta_shadow_rewrite(&module, 1, &output) &&
        pair->hand.arena.used == mark && module.roots == indexed;
    --relocated[1].code.data;
    ta_root_body newest = *program->root_bodies, older = newest;
    newest.previous = &older;
    image.root_bodies = &newest;
    --newest.code.length;
    passed &= !ta_shadow_roots(&module, &pair->hand.arena) && pair->hand.arena.used == mark && module.roots == indexed;
    ++newest.code.length;
    newest.owner = image.count;
    passed &= !ta_shadow_roots(&module, &pair->hand.arena) && pair->hand.arena.used == mark && module.roots == indexed;
    newest.owner = 1;
    --older.code.length;
    passed &= ta_shadow_roots(&module, &pair->hand.arena) && module.roots[1] == &newest;
    /* Equal code spans are not a substitute for distinct owner slots. */
    relocated[0] = relocated[1];
    older = newest;
    older.previous = NULL;
    older.owner = 0;
    passed &= ta_shadow_roots(&module, &pair->hand.arena) && module.roots[0] == &older && module.roots[1] == &newest;
    if (!passed) fprintf(stderr, "ir-test: selected root owners failed\n");
    return passed;
}

static bool ta_test_root_globals_and_landings(ta_test_pair *pair)
{
    bool passed = true;
    static const uint8_t types[] = {TA_DYNAMIC, TA_BOOLEAN, TA_NUMBER};
    for (size_t index = 0; index < sizeof types; ++index) {
        ta_test_begin(pair);
        pair->function = (ta_function){.result_type = types[index]};
        pair->tree.body.function = &pair->function;
        pair->tree.program.target = TA_TINYSCRIPT_TARGET_WASM;
        pair->tree.program.functions = &pair->function;
        pair->tree.program.function_count = 1;
        uint32_t root = ta_ir_global_get(&pair->ir, (ta_ir_global_get_fields){.global = 0, .type = types[index]});
        passed &= ta_ir_prepare(&pair->ir, &root, false) && ta_ir_emit(&pair->ir, &pair->tree.body, root) &&
            ta_wasm_body_finish(&pair->tree.body);
        ta_ir_end(&pair->ir);
        ta_image image = {.root_bodies = pair->tree.program.root_bodies, .functions = &pair->function, .count = 1};
        uint32_t offset = 24;
        ta_shadow_module module = {.image = &image, .globals_global = 1, .global_count = 1, .global_offsets = &offset};
        ta_shadow_output output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena};
        passed &= ta_shadow_roots(&module, &pair->hand.arena) && ta_shadow_rewrite(&module, 0, &output) && output.rewritten;
        uint8_t expected[] = {TA_OP_GLOBAL_GET, 1, types[index] == TA_DYNAMIC ? TA_OP_I64_LOAD : TA_OP_F64_LOAD,
            3, 24, TA_OP_END, TA_OP_END};
        size_t length = sizeof expected - 1;
        if (types[index] == TA_BOOLEAN) { expected[5] = TA_OP_I32_TRUNC_F64_S; ++length; }
        passed &= pair->hand.code.length == length && memcmp(pair->hand.code.data, expected, length) == 0;
    }
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.result_type = TA_DYNAMIC};
    pair->tree.body.function = &pair->function;
    pair->tree.program.target = TA_TINYSCRIPT_TARGET_WASM;
    pair->tree.program.functions = &pair->function;
    pair->tree.program.function_count = 1;
    ir->program = &pair->tree.program;
    uint32_t root = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_DYNAMIC});
    uint32_t guarded = ta_ir_try_table(ir, (ta_ir_try_table_fields){.tag = 0, .label = root, .type = TA_VOID});
    ta_ir_attach(ir, root, guarded);
    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = TA_DYNAMIC});
    ta_ir_attach(ir, guarded, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
    ta_ir_attach(ir, root, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC}));
    passed &= ta_ir_prepare(ir, &root, false) && ta_ir_emit(ir, &pair->tree.body, root) &&
        ta_wasm_body_finish(&pair->tree.body) && (ta_wasm_link(&pair->tree.program) == TA_WASM_LINKED);
    ta_ir_end(ir);
    ta_image image = {.root_bodies = pair->tree.program.root_bodies, .functions = &pair->function, .count = 1};
    bool collects = true;
    ta_shadow_module module = {.image = &image, .globals_global = 1, .may_collect = &collects};
    passed &= ta_shadow_roots(&module, &pair->hand.arena);
    const ta_root_selection *selection = module.roots != NULL && module.roots[0] != NULL ? &module.roots[0]->selection : NULL;
    passed &= selection != NULL && selection->sites != NULL && selection->sites->kind == TA_ROOT_LAND &&
        selection->sites->at == pair->function.code.data + pair->function.code.length - 1;
    ta_shadow_output output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena};
    passed &= ta_shadow_rewrite(&module, 0, &output) && output.rewritten;
    if (!passed) fprintf(stderr, "ir-test: selected globals and exception landings failed\n");
    return passed;
}

static size_t ta_test_occurrences(ta_bytes code, ta_bytes expected)
{
    size_t count = 0;
    for (size_t at = 0; at + expected.length <= code.length; ++at)
        if (memcmp(code.data + at, expected.data, expected.length) == 0) ++count;
    return count;
}

/* Structural targets survive selection; only calls which really save an activation add a resume
 * entry. Check the dense table itself, including piece-end/handler targets across an empty piece,
 * an implicit return, and the distinction between engine tails and pending non-tail bridges. */
static bool ta_test_suspend_entries(ta_test_pair *pair)
{
    enum { NONREENTRANT, INERT_INTRINSIC, REENTRANT_INTRINSIC, PROVEN_INTRINSIC, RAW_DEFINITION,
        SAVED_DEFINITION, INDIRECT, SUSPEND, TAIL_RAW, TAIL_SAVED, TAIL_PENDING, TAIL_INDIRECT,
        STRUCTURAL, PIECES, IMPLICIT_RETURN, SUSPEND_RETURN, BRANCH_END, HANDLER_END, SCENARIOS };
    static const uint8_t constant[] = {TA_OP_I64_CONST, 0}, selector[] = {TA_OP_I32_CONST, 0};
    static const uint8_t call[] = {TA_OP_CALL, 0}, indirect[] = {TA_OP_CALL_INDIRECT, 0, 0};
    static const uint8_t tail[] = {TA_OP_RETURN_CALL, 0}, tail_indirect[] = {TA_OP_RETURN_CALL_INDIRECT, 0, 0};
    static const uint8_t drop[] = {TA_OP_DROP}, lanes[] = {TA_DYNAMIC, TA_BOOLEAN};
    static const uint8_t yield_lanes[] = {TA_BOOLEAN, TA_DYNAMIC};
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        bool table = scenario == INDIRECT || scenario == TAIL_INDIRECT;
        bool suspended = scenario == SUSPEND || scenario == SUSPEND_RETURN;
        bool engine_tail = scenario == TAIL_RAW || scenario == TAIL_SAVED || scenario == TAIL_INDIRECT;
        bool saved = scenario == SAVED_DEFINITION || scenario == TAIL_SAVED || scenario == PIECES ||
            scenario == IMPLICIT_RETURN;
        bool structural = scenario == STRUCTURAL || scenario == PIECES || scenario == BRANCH_END || scenario == HANDLER_END;
        bool resumed = scenario == REENTRANT_INTRINSIC || saved ||
            scenario == INDIRECT || suspended || scenario == TAIL_PENDING;
        bool implicit = scenario == IMPLICIT_RETURN || scenario == SUSPEND_RETURN;
        uint32_t called = table || suspended ? 2u : 1u, count = called + (implicit ? 1u : 2u);
        ta_continuation_step steps[5] = {
            {.kind = TA_IR_I64_CONST, .result = TA_DYNAMIC, .leader = true}
        };
        ta_continuation_selection selected[5] = {{.code = {constant, sizeof constant}}};
        if (table) {
            steps[1] = (ta_continuation_step){.kind = TA_IR_I32_CONST, .height = 1, .result = TA_BOOLEAN};
            selected[1].code = (ta_bytes){selector, sizeof selector};
        }
        if (suspended) {
            steps[0].kind = TA_IR_I32_CONST;
            steps[0].result = TA_BOOLEAN;
            selected[0].code = (ta_bytes){selector, sizeof selector};
            steps[1] = (ta_continuation_step){.kind = TA_IR_I64_CONST, .height = 1, .result = TA_DYNAMIC};
            selected[1].code = (ta_bytes){constant, sizeof constant};
        }
        steps[called] = (ta_continuation_step){.kind = table ? TA_IR_CALL_INDIRECT : TA_IR_CALL_DEFINITION,
            .height = called, .pops = called, .arguments = suspended ? yield_lanes : lanes,
            .result = TA_DYNAMIC, .suspend = suspended};
        uint32_t resolved = scenario == NONREENTRANT ? 0 : 2;
        selected[called] = (ta_continuation_selection){.resolved = &resolved,
            .tail = engine_tail || scenario == TAIL_PENDING,
            .code = table ? (engine_tail ? (ta_bytes){tail_indirect, sizeof tail_indirect} : (ta_bytes){indirect, sizeof indirect}) :
                engine_tail ? (ta_bytes){tail, sizeof tail} : (ta_bytes){call, sizeof call}};
        selected[called].nonreentrant = scenario == NONREENTRANT || scenario == PROVEN_INTRINSIC || structural;
        if (scenario == INERT_INTRINSIC || scenario == REENTRANT_INTRINSIC || scenario == PROVEN_INTRINSIC || suspended) {
            steps[called].kind = TA_IR_CALL_INTRINSIC;
            steps[called].index = suspended ? TA_INTRINSIC_GENERATOR_YIELD :
                scenario == INERT_INTRINSIC ? TA_INTRINSIC_CELL_READ : TA_INTRINSIC_VALUE_TO_STRING;
        }
        if (scenario == INERT_INTRINSIC) {
            steps[0].kind = TA_IR_I32_CONST;
            steps[0].result = TA_BOOLEAN;
            steps[called].arguments = lanes + 1;
            selected[0].code = (ta_bytes){selector, sizeof selector};
        }
        if (!implicit) {
            steps[called + 1] = (ta_continuation_step){.kind = TA_IR_DROP, .height = 1,
                .pops = 1, .arguments = lanes, .result = TA_VOID, .leader = structural};
            selected[called + 1].code = (ta_bytes){drop, sizeof drop};
        }
        if (scenario == BRANCH_END || scenario == HANDLER_END) {
            count = 5;
            steps[2].leader = false;
            steps[3] = (ta_continuation_step){.kind = scenario == BRANCH_END ? TA_IR_BR : TA_IR_RETURN,
                .result = TA_VOID, .branch = {.target = 4, .result = TA_VOID}};
            steps[4] = scenario == BRANCH_END ? (ta_continuation_step){.kind = TA_IR_RETURN,
                .result = TA_VOID, .leader = true} : steps[2];
            steps[4].leader = true;
            selected[4] = selected[2];
        }
        for (uint32_t index = 0; index < count; ++index) steps[index].handler = UINT32_MAX;
        if (scenario == HANDLER_END) steps[called].handler = 4;
        ta_continuation_piece piece = {.plan = {.steps = steps, .count = count, .maximum = called}, .selected = selected};
        ta_continuation_piece first = {0}, empty = {0};
        if (scenario == PIECES || scenario == BRANCH_END || scenario == HANDLER_END) {
            uint32_t split = scenario == PIECES ? 2u : 4u;
            first = piece;
            first.plan.count = split;
            empty.previous = &first;
            piece.previous = &empty;
            piece.plan.steps += split;
            piece.plan.count -= split;
            piece.selected += split;
            steps[split].leader = true;
        }
        ta_function functions[2] = {
            {.result_type = implicit ? TA_DYNAMIC : TA_VOID, .code = {constant, sizeof constant}},
            {.parameter_count = 1, .parameter_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC,
                .recursive_activation = saved, .suspending_path = saved || scenario == TAIL_PENDING,
                .pending_suspending_path = scenario == TAIL_PENDING}
        };
        ta_frame_live live = {.code = functions[0].code, .pieces = &piece};
        uint16_t intrinsic = TA_INTRINSIC_VALUE_TO_STRING;
        ta_image image = {.frame_liveness = &live, .functions = functions, .count = 2,
            .import_count = 1, .imports = &intrinsic};
        ta_shadow_module module = {.image = &image, .globals_global = 1};
        ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
        bool checked = ta_suspend_rewrite(&module, functions, &output) && output.output.rewritten;
        uint8_t states = (uint8_t)(2 + (!implicit && ((resumed && !engine_tail) || structural)));
        /* No parameters/locals: local 1 is the dispatch position. IDs must remain dense. */
        uint8_t expected[] = {TA_OP_LOCAL_GET, 1, TA_OP_BR_TABLE, states, 0, 1, 2, 2};
        if (states == 2) expected[6] = 1;
        checked &= ta_test_occurrences((ta_bytes){pair->hand.code.data, pair->hand.code.length},
            (ta_bytes){expected, (size_t)states + 5}) == 1;
        passed &= checked;
        if (!checked) fprintf(stderr, "ir-test: selected continuation entries scenario %u, expected %u states\n", scenario, states);
    }
    return passed;
}

/* Saved call windows copy raw slots without a local round trip. Mixed i32s still
 * become signed numeric lanes, indirect targets stay out of the argument range,
 * and selector-synthesized operands keep the original stack-based marshalling. */
static bool ta_test_suspend_arguments(ta_test_pair *pair)
{
    static const uint8_t call[] = {TA_OP_CALL, 1}, indirect[] = {TA_OP_CALL_INDIRECT, 0, 0};
    static const uint8_t prefixed[] = {TA_OP_I32_CONST, 0, TA_OP_CALL, 1};
    static const uint8_t single[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I64_LOAD, 3, 112,
        TA_OP_I64_STORE, 3, 120
    };
    static const uint8_t numeric[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 112,
        TA_OP_F64_CONVERT_I32_S, TA_OP_I64_REINTERPRET_F64, TA_OP_I64_STORE, 3, 120
    };
    static const uint8_t narrow[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 112,
        TA_OP_I64_EXTEND_I32_U, TA_OP_I64_STORE, 3, 120
    };
    static const uint8_t mixed[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_I32_CONST, 0xa8, 1, TA_OP_I32_ADD,
        TA_OP_LOCAL_GET, 0, TA_OP_I32_CONST, 0xf0, 0, TA_OP_I32_ADD,
        TA_OP_I32_CONST, 16, TA_OP_BULK_MEMORY, TA_MEMORY_COPY, 0, 0,
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 0x80, 1,
        TA_OP_I64_EXTEND_I32_U, TA_OP_I64_STORE, 3, 0xb8, 1,
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 0x88, 1,
        TA_OP_F64_CONVERT_I32_S, TA_OP_I64_REINTERPRET_F64, TA_OP_I64_STORE, 3, 0xc0, 1,
        TA_OP_LOCAL_GET, 0, TA_OP_I32_CONST, 0xc8, 1, TA_OP_I32_ADD,
        TA_OP_LOCAL_GET, 0, TA_OP_I32_CONST, 0x90, 1, TA_OP_I32_ADD,
        TA_OP_I32_CONST, 16, TA_OP_BULK_MEMORY, TA_MEMORY_COPY, 0, 0,
        TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 0xa0, 1,
        TA_OP_F64_CONVERT_I32_S, TA_OP_I64_REINTERPRET_F64, TA_OP_I64_STORE, 3, 0xd8, 1
    };
    static const uint8_t copy[] = {TA_OP_BULK_MEMORY, TA_MEMORY_COPY, 0, 0};
    static const uint8_t target[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_I32_LOAD, 2, 120, TA_OP_I64_EXTEND_I32_U,
        TA_OP_LOCAL_SET, 4, TA_OP_LOCAL_GET, 0, TA_OP_LOCAL_GET, 4,
        TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_TARGET
    };
    static const uint8_t fallback[] = {
        TA_OP_LOCAL_GET, 0, TA_OP_I64_LOAD, 3, 112, TA_OP_I32_CONST, 0,
        TA_OP_LOCAL_GET, 0, TA_OP_I64_CONST, 1, TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_TARGET,
        TA_OP_F64_CONVERT_I32_S, TA_OP_I64_REINTERPRET_F64
    };
    static const uint8_t lanes[] = {TA_I64, TA_NUMBER, TA_F32, TA_BOOLEAN};
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 8; ++scenario) {
        ta_test_begin(pair);
        bool table = scenario == 6, prefix = scenario == 7;
        uint32_t count = scenario == 4 ? 7u : scenario == 5 ? 0u : prefix ? 2u : 1u;
        uint32_t pops = prefix ? 1u : count + table;
        uint8_t arguments[] = {TA_I64, TA_NUMBER, TA_F32, TA_BOOLEAN, TA_I64, TA_NUMBER, TA_BOOLEAN};
        if (scenario < 4) arguments[0] = lanes[scenario];
        if (table) arguments[1] = TA_BOOLEAN;
        ta_function functions[2] = {
            {.code = {call, sizeof call}, .result_type = TA_VOID},
            {.parameter_count = count, .result_type = TA_VOID, .suspending_path = true, .recursive_activation = true}
        };
        for (uint32_t argument = 0; argument < count; ++argument)
            functions[1].parameter_types[argument] = prefix ? (argument ? TA_BOOLEAN : TA_I64) : arguments[argument];
        ta_continuation_step steps[] = {
            {.kind = table ? TA_IR_CALL_INDIRECT : TA_IR_CALL_DEFINITION,
                .height = pops, .pops = pops, .arguments = arguments, .result = TA_VOID,
                .handler = UINT32_MAX, .leader = true},
            {.kind = TA_IR_RETURN, .result = TA_VOID, .handler = UINT32_MAX}
        };
        ta_continuation_selection selected[] = {
            {.code = table ? (ta_bytes){indirect, sizeof indirect} : prefix ?
                (ta_bytes){prefixed, sizeof prefixed} : (ta_bytes){call, sizeof call},
                .target = 1, .prefix = prefix ? 2u : 0u}, {0}
        };
        ta_continuation_piece piece = {.plan = {.steps = steps, .count = 2, .maximum = pops}, .selected = selected};
        ta_frame_live live = {.code = functions[0].code, .pieces = &piece};
        ta_image image = {.functions = functions, .count = 2, .frame_liveness = &live};
        ta_shadow_module module = {.image = &image, .globals_global = 1};
        ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
        bool checked = ta_suspend_rewrite(&module, functions, &output) && output.output.rewritten;
        ta_bytes emitted = {pair->hand.code.data, pair->hand.code.length};
        /* Every body also has its existing resume-frame copy. */
        checked &= ta_test_occurrences(emitted, (ta_bytes){copy, sizeof copy}) == (scenario == 4 ? 3u : 1u);
        ta_bytes expected = scenario < 2 ? (ta_bytes){single, sizeof single} : scenario == 2 ?
            (ta_bytes){narrow, sizeof narrow} : scenario == 3 ?
            (ta_bytes){numeric, sizeof numeric} : scenario == 4 ? (ta_bytes){mixed, sizeof mixed} :
            table ? (ta_bytes){target, sizeof target} : (ta_bytes){fallback, sizeof fallback};
        if (scenario != 5) checked &= ta_test_occurrences(emitted, expected) == 1;
        checked &= output.width == TA_SUSPEND_HEADER + pops + count;
        if (!checked) fprintf(stderr, "ir-test: saved argument window scenario %u failed\n", scenario);
        passed &= checked;
    }
    return passed;
}

/* The saved-body emitter consumes plan lanes, not decoded code. Straight-line values stay on
 * the engine stack in all four machine lanes; every entry, handler edge and call (including a
 * nonreentrant import) still materializes the same slots. A local.tee keeps its root write. */
static bool ta_test_suspend_stack(ta_test_pair *pair)
{
    enum { STRAIGHT, LEADER, HANDLER, IMPORT, LOCAL_ROOT, PREFIX, PIECES, IMPLICIT_RETURN, RETURN, BRANCH, SCENARIOS };
    static const struct { uint8_t lane, opcode; } lanes[] = {
        {TA_BOOLEAN, TA_OP_I32_ADD}, {TA_I64, TA_OP_I64_ADD},
        {TA_NUMBER, TA_OP_F64_ADD}, {TA_F32, TA_OP_F32_ADD}
    };
    static const uint8_t first[] = {TA_OP_LOCAL_GET, 0}, second[] = {TA_OP_LOCAL_GET, 1};
    static const uint8_t drop[] = {TA_OP_DROP}, tee[] = {TA_OP_LOCAL_TEE, 0}, call[] = {TA_OP_CALL, 0};
    bool passed = true;
    for (uint32_t lane_index = 0; lane_index < sizeof lanes / sizeof lanes[0]; ++lane_index)
        for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
            ta_test_begin(pair);
            uint8_t lane = lanes[lane_index].lane, opcode = lanes[lane_index].opcode;
            uint8_t arguments[] = {lane, lane};
            ta_continuation_step steps[5] = {
                {.kind = TA_IR_LOCAL_GET, .height = 0, .result = lane, .leader = true},
                {.kind = TA_IR_LOCAL_GET, .index = 1, .height = 1, .result = lane},
                {.kind = TA_IR_BINARY, .height = 2, .pops = 2, .arguments = arguments, .result = lane},
                {.kind = TA_IR_DROP, .height = 1, .pops = 1, .arguments = arguments, .result = TA_VOID}
            };
            ta_continuation_selection selected[5] = {
                {.code = {first, sizeof first}}, {.code = {second, sizeof second}},
                {.code = {&opcode, 1}}, {.code = {drop, sizeof drop}}
            };
            uint32_t count = 4;
            if (scenario == LEADER) steps[2].leader = true;
            if (scenario == PREFIX) steps[1].leader = true;
            if (scenario == IMPORT || scenario == LOCAL_ROOT) {
                steps[4] = steps[3]; selected[4] = selected[3];
                steps[3] = steps[2]; selected[3] = selected[2];
                steps[2] = (ta_continuation_step){.kind = scenario == LOCAL_ROOT ? TA_IR_LOCAL_TEE : TA_IR_CALL_DEFINITION,
                    .height = 2, .pops = 1, .arguments = arguments, .result = lane};
                selected[2] = (ta_continuation_selection){.nonreentrant = scenario == IMPORT,
                    .code = scenario == LOCAL_ROOT ? (ta_bytes){tee, sizeof tee} : (ta_bytes){call, sizeof call}};
                count = 5;
            }
            for (uint32_t index = 0; index < count; ++index)
                steps[index].handler = scenario == HANDLER && index >= 2 ? 0 : UINT32_MAX;
            if (scenario == IMPLICIT_RETURN) --count;
            if (scenario == RETURN) steps[3].kind = TA_IR_RETURN;
            if (scenario == BRANCH) {
                steps[3].kind = TA_IR_BR;
                steps[3].branch = (ta_continuation_edge){.target = count, .result = lane};
            }
            ta_continuation_piece piece = {.plan = {.steps = steps, .count = count, .maximum = 2}, .selected = selected};
            ta_continuation_piece previous = {0};
            if (scenario == PIECES) {
                previous = piece;
                previous.plan.count = 2;
                piece.previous = &previous;
                piece.plan.steps += 2;
                piece.plan.count -= 2;
                piece.selected += 2;
                steps[2].leader = true;
            }
            pair->function = (ta_function){.parameter_count = 2, .parameter_types = {lane, lane},
                .result_type = scenario == RETURN || scenario == IMPLICIT_RETURN || scenario == BRANCH ? lane : TA_VOID,
                .code = {first, sizeof first}};
            ta_frame_live live = {.code = pair->function.code, .pieces = &piece};
            uint16_t intrinsic = TA_INTRINSIC_VALUE_TO_NUMBER;
            ta_image image = {.frame_liveness = &live, .functions = &pair->function, .count = 1,
                .import_count = 1, .imports = &intrinsic};
            ta_shadow_module module = {.image = &image, .globals_global = 1};
            ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
            bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten &&
                output.width == TA_SUSPEND_HEADER + 4;
            ta_bytes code = {pair->hand.code.data, pair->hand.code.length};
            if (scenario == STRAIGHT) {
                ta_writer *writer = &pair->tree.body.writer;
                for (uint32_t parameter = 0; parameter < 2; ++parameter) {
                    ta_index_instruction(writer, TA_OP_LOCAL_GET, 2);
                    ta_write_byte(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_I32_LOAD);
                    ta_write_unsigned(writer, lane == TA_NUMBER || lane == TA_I64 ? 3 : 2);
                    ta_write_unsigned(writer, 8 * (TA_SUSPEND_HEADER + parameter));
                    if (lane == TA_F32) ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
                }
                ta_write_byte(writer, opcode);
                ta_write_byte(writer, TA_OP_DROP);
                checked &= ta_test_occurrences(code, (ta_bytes){pair->tree.code.data, pair->tree.code.length}) == 1;
            }
            /* With two saved parameters, local 2 is the frame and local 6 is the i64 temporary.
             * Check exact typed stores, independently of entry/header traffic or bulk copying. */
            for (uint32_t operand = 0; operand < 3; ++operand) {
                uint32_t slot = TA_SUSPEND_HEADER + (operand == 0 ? 0 : operand + 1);
                uint32_t stores = operand == 0 ? (scenario == LOCAL_ROOT ? 2u : 1u) :
                    scenario == STRAIGHT || scenario == LOCAL_ROOT ? 0u :
                    scenario == IMPLICIT_RETURN || scenario == RETURN ? (operand == 1 ? 1u : 0u) :
                    scenario == BRANCH ? (operand == 1 ? 2u : 0u) :
                    scenario == IMPORT && operand == 2 ? 2u : 1u;
                pair->tree.code.length = 0;
                ta_writer *writer = &pair->tree.body.writer;
                if (lane == TA_NUMBER) ta_write_byte(writer, TA_OP_I64_REINTERPRET_F64);
                if (lane == TA_F32) ta_write_byte(writer, TA_OP_I32_REINTERPRET_F32);
                if (lane == TA_BOOLEAN || lane == TA_F32) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
                ta_index_instruction(writer, TA_OP_LOCAL_SET, 6);
                ta_index_instruction(writer, TA_OP_LOCAL_GET, 2);
                ta_index_instruction(writer, TA_OP_LOCAL_GET, 6);
                ta_write_byte(writer, TA_OP_I64_STORE);
                ta_write_unsigned(writer, 3);
                ta_write_unsigned(writer, 8 * slot);
                size_t actual = ta_test_occurrences(code, (ta_bytes){pair->tree.code.data, pair->tree.code.length});
                if (actual != stores) {
                    fprintf(stderr, "ir-test: saved stack slot %u has %zu stores, expected %u\n", slot, actual, stores);
                    checked = false;
                }
                if (operand == 1 && (scenario == LEADER || scenario == PIECES || scenario == HANDLER)) {
                    /* A dispatch label closes only after flushing the old engine stack, and
                     * every entry reloads operands inside the label, in their original order. */
                    if (scenario != HANDLER) ta_write_byte(writer, TA_OP_END);
                    for (uint32_t argument = 0; argument < 2; ++argument) {
                        ta_index_instruction(writer, TA_OP_LOCAL_GET, 2);
                        ta_write_byte(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_I32_LOAD);
                        ta_write_unsigned(writer, lane == TA_NUMBER || lane == TA_I64 ? 3 : 2);
                        ta_write_unsigned(writer, 8 * (slot + argument));
                        if (lane == TA_F32) ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
                    }
                    ta_write_byte(writer, opcode);
                    ta_write_byte(writer, TA_OP_DROP);
                    checked &= ta_test_occurrences(code, (ta_bytes){pair->tree.code.data, pair->tree.code.length}) == 1;
                }
            }
            if (!checked) {
                fprintf(stderr, "ir-test: saved stack lane %u scenario %u failed\n", lane_index, scenario);
                passed = false;
            }
            ta_ir_end(&pair->ir);
        }
    /* A real verified plan mixes lanes while a tagged value remains below a floating-point
     * expression. Its unary conversions must update the resident lane, not reload old bits. */
    ta_test_begin(pair);
    ta_ir *ir = &pair->ir;
    pair->function = (ta_function){.parameter_count = 2, .parameter_types = {TA_DYNAMIC, TA_NUMBER}, .result_type = TA_VOID};
    pair->tree.body.function = &pair->function;
    ir->function = &pair->function;
    ir->result = TA_VOID;
    uint32_t root = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_ir_binary(ir, (ta_ir_binary_fields){
        .opcode = TA_IR_OP_I64_ADD, .left = ta_test_local(ir, 0, TA_DYNAMIC),
        .right = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I64_REINTERPRET_F64,
            .operand = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_F64_NEG,
                .operand = ta_test_local(ir, 1, TA_NUMBER)})})})});
    ta_continuation_piece piece = {0};
    bool checked = ta_ir_prepare(ir, &root, false) &&
        ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
        ta_ir_select_continuation(ir, &pair->tree.body, &piece);
    pair->function.code = (ta_bytes){pair->tree.code.data, pair->tree.code.length};
    ta_frame_live live = {.code = pair->function.code, .pieces = &piece};
    ta_image image = {.frame_liveness = &live, .functions = &pair->function, .count = 1};
    ta_shadow_module module = {.image = &image, .globals_global = 1};
    ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
    checked = checked && ta_suspend_rewrite(&module, &pair->function, &output);
    static const uint8_t expected[] = {TA_OP_LOCAL_GET, 2, TA_OP_I64_LOAD, 3, 8 * TA_SUSPEND_HEADER,
        TA_OP_LOCAL_GET, 2, TA_OP_F64_LOAD, 3, 8 * (TA_SUSPEND_HEADER + 1),
        TA_OP_F64_NEG, TA_OP_I64_REINTERPRET_F64, TA_OP_I64_ADD, TA_OP_DROP};
    checked = checked && ta_test_occurrences((ta_bytes){pair->hand.code.data, pair->hand.code.length},
        (ta_bytes){expected, sizeof expected}) == 1;
    if (!checked) fprintf(stderr, "ir-test: verified mixed-lane saved stack failed\n");
    passed &= checked;
    ta_ir_end(ir);
    return passed;
}

/* Saved locals have no engine reads or writes, except a parameter's initial read. Compact maps
 * keep unsaved locals ordinary; the conservative fallback makes all locals slot-backed. Both
 * paths use raw lanes, so tee cannot convert NaNs, signed zero or tagged reference bits. */
static bool ta_test_suspend_locals(ta_test_pair *pair)
{
    static const uint8_t lanes[] = {TA_BOOLEAN, TA_I64, TA_NUMBER, TA_F32};
    bool passed = true;
    for (size_t lane_index = 0; lane_index < sizeof lanes; ++lane_index)
        for (uint32_t compact = 0; compact < 2; ++compact) {
            ta_test_begin(pair);
            uint8_t lane = lanes[lane_index];
            static const uint8_t kinds[] = {TA_IR_LOCAL_GET, TA_IR_DROP, TA_IR_LOCAL_GET,
                TA_IR_LOCAL_TEE, TA_IR_LOCAL_TEE, TA_IR_LOCAL_SET, TA_IR_LOCAL_GET, TA_IR_DROP};
            static const uint8_t indices[] = {1, 0, 0, 1, 2, 0, 1, 0};
            static const uint8_t opcodes[] = {TA_OP_LOCAL_GET, TA_OP_DROP, TA_OP_LOCAL_GET,
                TA_OP_LOCAL_TEE, TA_OP_LOCAL_TEE, TA_OP_LOCAL_SET, TA_OP_LOCAL_GET, TA_OP_DROP};
            ta_continuation_step steps[sizeof kinds] = {0};
            ta_continuation_selection selected[sizeof kinds] = {0};
            uint8_t leaves[sizeof kinds][2];
            for (uint32_t index = 0; index < sizeof kinds; ++index) {
                bool get = kinds[index] == TA_IR_LOCAL_GET, tee = kinds[index] == TA_IR_LOCAL_TEE;
                steps[index] = (ta_continuation_step){.kind = kinds[index], .index = indices[index],
                    .height = get ? 0 : 1, .pops = get ? 0 : 1, .arguments = &lane,
                    .result = get || tee ? lane : TA_VOID, .leader = index == 0, .handler = UINT32_MAX};
                leaves[index][0] = opcodes[index]; leaves[index][1] = indices[index];
                selected[index].code = (ta_bytes){leaves[index], kinds[index] == TA_IR_DROP ? 1 : 2};
            }
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {lane},
                .local_count = 2, .local_types = {lane, lane}, .result_type = TA_VOID,
                .code = {leaves[0], sizeof leaves[0]}};
            ta_continuation_piece piece = {.plan = {.steps = steps, .count = sizeof kinds, .maximum = 1},
                .selected = selected};
            ta_frame_live *live = ta_allocate(&pair->tree.arena, sizeof *live + 3, _Alignof(ta_frame_live));
            if (live == NULL) return false;
            *live = (ta_frame_live){.code = pair->function.code, .pieces = &piece, .count = compact ? 3 : 0};
            live->locals[0] = live->locals[1] = 1; live->locals[2] = 0;
            ta_image image = {.functions = &pair->function, .count = 1, .frame_liveness = live};
            ta_shadow_module module = {.image = &image, .globals_global = 1};
            ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
            bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten &&
                output.width == TA_SUSPEND_HEADER + (compact ? 3u : 4u);
            ta_bytes code = {pair->hand.code.data, pair->hand.code.length};
            for (uint32_t local = 0; local < 3; ++local)
                for (uint32_t operation = 0; operation < 3; ++operation) {
                    uint8_t access[] = {operation == 0 ? TA_OP_LOCAL_GET : operation == 1 ? TA_OP_LOCAL_SET : TA_OP_LOCAL_TEE,
                        (uint8_t)local};
                    size_t expected = local == 0 && operation == 0 ? 1u :
                        compact && local == 2 && operation == 2 ? 1u : 0u;
                    checked &= ta_test_occurrences(code, (ta_bytes){access, sizeof access}) == expected;
                }
            /* Exactly two reads of local 1: its initial zero, then tee's value after its store.
             * The later explicit read makes three. There is no fourth resume-prologue reload. */
            ta_writer *writer = &pair->tree.body.writer;
            ta_index_instruction(writer, TA_OP_LOCAL_GET, 3);
            ta_write_byte(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_I32_LOAD);
            ta_write_unsigned(writer, lane == TA_NUMBER || lane == TA_I64 ? 3 : 2);
            ta_write_unsigned(writer, 8 * (TA_SUSPEND_HEADER + 1));
            if (lane == TA_F32) ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
            checked &= ta_test_occurrences(code, (ta_bytes){pair->tree.code.data, pair->tree.code.length}) == 3;
            if (!checked) fprintf(stderr, "ir-test: sole saved-local storage lane %u, compact %u failed\n", lane, compact);
            passed &= checked;
            ta_ir_end(&pair->ir);
        }
    return passed;
}

static bool ta_test_suspend_shared_slots(ta_test_pair *pair)
{
    static const uint8_t lanes[] = {TA_BOOLEAN, TA_I64, TA_NUMBER, TA_F32};
    static const uint8_t kinds[] = {TA_IR_LOCAL_GET, TA_IR_LOCAL_SET, TA_IR_LOCAL_GET, TA_IR_DROP,
        TA_IR_LOCAL_GET, TA_IR_LOCAL_TEE, TA_IR_DROP, TA_IR_LOCAL_GET, TA_IR_DROP};
    static const uint8_t indices[] = {0, 1, 1, 0, 0, 2, 0, 2, 0};
    static const uint8_t opcodes[] = {TA_OP_LOCAL_GET, TA_OP_LOCAL_SET, TA_OP_LOCAL_GET, TA_OP_DROP,
        TA_OP_LOCAL_GET, TA_OP_LOCAL_TEE, TA_OP_DROP, TA_OP_LOCAL_GET, TA_OP_DROP};
    bool passed = true;
    for (size_t lane_index = 0; lane_index < sizeof lanes; ++lane_index)
        for (uint32_t scenario = 0; scenario < 4; ++scenario) {
            ta_test_begin(pair);
            uint8_t lane = lanes[lane_index];
            ta_continuation_step steps[sizeof kinds] = {0};
            ta_continuation_selection selected[sizeof kinds] = {0};
            uint8_t leaves[sizeof kinds][2];
            for (uint32_t index = 0; index < sizeof kinds; ++index) {
                bool get = kinds[index] == TA_IR_LOCAL_GET, tee = kinds[index] == TA_IR_LOCAL_TEE;
                steps[index] = (ta_continuation_step){.kind = kinds[index], .index = indices[index],
                    .height = get ? 0 : 1, .pops = get ? 0 : 1, .arguments = &lane,
                    .result = get || tee ? lane : TA_VOID, .leader = index == 0, .handler = UINT32_MAX};
                leaves[index][0] = opcodes[index]; leaves[index][1] = indices[index];
                selected[index].code = (ta_bytes){leaves[index], kinds[index] == TA_IR_DROP ? 1 : 2};
            }
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {lane},
                .local_count = 2, .local_types = {lane, lane}, .result_type = TA_VOID,
                .code = {leaves[0], sizeof leaves[0]}};
            ta_continuation_piece earlier = {0};
            ta_continuation_piece piece = {.plan = {.steps = steps, .count = sizeof kinds, .maximum = 1},
                .selected = selected, .previous = scenario == 3 ? &earlier : NULL};
            ta_frame_interval intervals[] = {{0, 30}, {3, 9}, {12, 24}};
            if (scenario == 2) intervals[2].first = 9; /* Inclusive endpoints interfere. */
            ta_frame_live *live = ta_allocate(&pair->tree.arena, sizeof *live + 3, _Alignof(ta_frame_live));
            if (live == NULL) return false;
            *live = (ta_frame_live){.code = pair->function.code, .pieces = &piece, .count = 3,
                .intervals = scenario == 1 ? NULL : intervals};
            live->locals[0] = live->locals[1] = live->locals[2] = 1;
            ta_image image = {.functions = &pair->function, .count = 1, .frame_liveness = live};
            ta_shadow_module module = {.image = &image, .globals_global = 1};
            ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
            bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten &&
                output.width == TA_SUSPEND_HEADER + (scenario == 0 ? 3u : 4u);
            /* Both nonparameters' reads, including tee's result, use the same raw-lane slot.
             * Parameters retain their own slot even if their intervals would permit reuse. */
            ta_writer *writer = &pair->tree.body.writer;
            ta_index_instruction(writer, TA_OP_LOCAL_GET, 3);
            ta_write_byte(writer, lane == TA_NUMBER ? TA_OP_F64_LOAD : lane == TA_I64 ? TA_OP_I64_LOAD : TA_OP_I32_LOAD);
            ta_write_unsigned(writer, lane == TA_NUMBER || lane == TA_I64 ? 3 : 2);
            ta_write_unsigned(writer, 8 * (TA_SUSPEND_HEADER + 1));
            if (lane == TA_F32) ta_write_byte(writer, TA_OP_F32_REINTERPRET_I32);
            checked &= ta_test_occurrences((ta_bytes){pair->hand.code.data, pair->hand.code.length},
                (ta_bytes){pair->tree.code.data, pair->tree.code.length}) == (scenario == 0 ? 3u : 1u);
            if (!checked) fprintf(stderr, "ir-test: shared saved slots lane %u scenario %u failed\n", lane, scenario);
            passed &= checked;
            ta_ir_end(&pair->ir);
        }
    return passed;
}

static bool ta_test_undefined_global_section(ta_test_pair *pair)
{
    ta_image image = {.functions = &pair->function, .count = 1, .target = TA_TINYSCRIPT_TARGET_WASM,
        .root_bodies = pair->tree.program.root_bodies, .frame_liveness = pair->tree.program.frame_liveness,
        .wasm_undefined_global = true};
    pair->hand.code.length = 0;
    if (ta_emit(&image, &pair->hand.code, &pair->hand.arena) != TA_EMITTED) return false;
    /* Emission has finished with its scratch. Open the image as an embedder would. */
    ta_tinyscript_program *loaded;
    ta_tinyscript_program_request request = {.image = {pair->hand.code.data, pair->hand.code.length},
        .workspace = {pair->hand.scratch, sizeof pair->hand.scratch, 0}};
    if (ta_tinyscript_program_open(&request, &loaded, NULL) != TA_TINYSCRIPT_OK) return false;
    ta_tinyscript_program_close(loaded);
    return true;
}

/* Sharing changes only the selected encoding. Detached nodes do not earn a global; tiny trees,
 * raw i64 values, instruction ordinals and speculative emission retain their original contracts. */
static bool ta_test_shared_undefined(ta_test_pair *pair)
{
    static const uint32_t bindings[] = {0, 124, 125, 16380, 16381, UINT32_MAX - 4u, UINT32_MAX - 3u};
    bool passed = true;
    for (uint32_t suspended = 0; suspended < 2; ++suspended)
        for (uint32_t uses = 7; uses <= 8; ++uses)
            for (size_t boundary = 0; boundary < sizeof bindings / sizeof bindings[0]; ++boundary) {
                ta_test_begin(pair);
                ta_ir *ir = &pair->ir;
                ta_program *program = &pair->tree.program;
                ta_body *body = &pair->tree.body;
                pair->function = (ta_function){.async = suspended != 0, .result_type = TA_VOID,
                    .local_count = 1, .local_types = {TA_DYNAMIC}};
                body->function = &pair->function;
                program->target = TA_TINYSCRIPT_TARGET_WASM;
                program->functions = &pair->function;
                program->function_count = 1;
                program->binding_count = bindings[boundary];
                program->code = pair->tree.code;
                body->writer.output = &program->code;
                ir->function = &pair->function;
                ir->program = program;
                ir->result = TA_VOID;
                /* These unused arena nodes must not turn the seven-use tree into a shared one. */
                for (uint32_t i = 0; i < 8; ++i)
                    (void)ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID)});
                uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
                bool shared = uses == 8 && bindings[boundary] <= UINT32_MAX - 4u;
                for (uint32_t i = 0; i <= uses; ++i) {
                    uint64_t bits = i < uses ? ta_tag_prefix(TA_VOID) : 1;
                    ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = 0, .variable = TA_DYNAMIC,
                        .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = bits, .type = TA_DYNAMIC})}));
                    if (shared && i < uses)
                        ta_index_instruction(&pair->hand.body.writer, TA_OP_GLOBAL_GET, bindings[boundary] + 3u);
                    else {
                        ta_write_byte(&pair->hand.body.writer, TA_OP_I64_CONST);
                        ta_write_signed64(&pair->hand.body.writer, bits);
                    }
                    ta_index_instruction(&pair->hand.body.writer, TA_OP_LOCAL_SET, 0);
                }
                passed &= ta_ir_prepare(ir, &root, false);
                ta_emission_mark mark = ta_mark_emission(body);
                for (uint32_t attempt = 0; attempt < 2; ++attempt) {
                    passed &= ta_ir_emit_code(ir, body, root) &&
                        program->wasm_undefined_global == (shared ? bindings[boundary] + 4u : 0) &&
                        body->wasm_ordinal == 2u * (uses + 1u) && ta_mark_token(body, TA_TEST_SITE);
                    passed &= program->positions != NULL && program->positions->ordinal == body->wasm_ordinal;
                    passed &= ta_body_finish(body);
                    ta_write_byte(&pair->hand.body.writer, TA_OP_END);
                    passed &= program->code.length == pair->hand.code.length &&
                        memcmp(program->code.data, pair->hand.code.data, program->code.length) == 0;
                    --pair->hand.code.length;
                    if (!suspended && program->root_bodies != NULL)
                        for (const ta_root_site *site = program->root_bodies->selection.sites; site != NULL; site = site->previous)
                            passed &= site->kind != TA_ROOT_READ_GLOBAL;
                    if (shared && !suspended && boundary == 0 && attempt == 1)
                        passed &= ta_test_undefined_global_section(pair);
                    ta_restore_emission(body, &mark);
                    passed &= program->wasm_undefined_global == 0 && program->positions == NULL &&
                        program->code.length == 0 && body->wasm_ordinal == 0 && body->roots == NULL && body->pieces == NULL;
                }
                ta_ir_end(ir);
            }
    if (!passed) fprintf(stderr, "ir-test: shared undefined selection, ordinals or rollback failed\n");
    return passed;
}

/* Driver padding is selected from semantic call operands, including a named initializer's key.
 * The constant global is not another mutable binding or a source-visible global read. */
static bool ta_test_shared_undefined_padding(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t suspended = 0; suspended < 2; ++suspended)
        for (uint32_t scenario = 0; scenario < 3; ++scenario) {
            bool named = scenario == 1;
            uint32_t carried = named ? 1u : scenario == 0 ? 0u : 4u;
            uint32_t width = scenario == 0 ? 0u : 12u;
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            ta_program *program = &pair->tree.program;
            ta_body *body = &pair->tree.body;
            pair->function = (ta_function){.async = suspended != 0, .result_type = TA_DYNAMIC};
            body->function = &pair->function;
            program->target = TA_TINYSCRIPT_TARGET_WASM;
            program->functions = &pair->function;
            program->function_count = 1;
            program->arity = 12;
            ir->program = program;
            ir->function = &pair->function;
            ir->result = TA_DYNAMIC;
            uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
                .type = TA_DYNAMIC, .site = TA_TEST_SITE});
            ir->nodes[call].bits = named ? TA_IR_CALL_NAMED_INITIALIZER : TA_IR_CALL_ARGUMENTS;
            for (uint32_t operand = 0; operand < 2u + carried; ++operand)
                ta_ir_attach(ir, call, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 1, .type = TA_DYNAMIC}));
            passed &= ta_ir_prepare(ir, &call, false) && ta_ir_emit_code(ir, body, call) &&
                program->wasm_undefined_global == (width ? 4u : 0u);
            for (uint32_t operand = 0; operand < 2u + carried; ++operand) {
                ta_write_byte(&pair->hand.body.writer, TA_OP_I64_CONST);
                ta_write_signed64(&pair->hand.body.writer, 1);
            }
            for (uint32_t lane = carried; lane < width; ++lane)
                ta_index_instruction(&pair->hand.body.writer, TA_OP_GLOBAL_GET, 3);
            ta_integer(&pair->hand.body.writer, named ? 0u : carried);
            size_t prefix = pair->hand.code.length;
            passed &= pair->tree.code.length == prefix + 3u && memcmp(pair->tree.code.data, pair->hand.code.data, prefix) == 0;
            passed &= body->wasm_ordinal == width + 4 && program->positions != NULL && program->positions->ordinal == width + 3;
            ta_ir_end(ir);
        }
    if (!passed) fprintf(stderr, "ir-test: shared undefined driver padding failed\n");
    return passed;
}

/* Primitive-box proofs survive both selection paths, without mistaking an
 * unknown tagged operand or an object handle for a callback-free conversion. */
static bool ta_test_reentry_selection(ta_test_pair *pair)
{
    static const uint8_t types[] = {TA_DYNAMIC, TA_NUMBER, TA_STRING, TA_RECORD};
    bool passed = !ta_intrinsic_reenters(TA_INTRINSIC_ARRAY_APPEND) &&
        ta_intrinsic_reenters(TA_INTRINSIC_ARRAY_READ) && ta_intrinsic_reenters(TA_INTRINSIC_PROPERTY_READ);
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t operation = 0; operation < 2; ++operation)
            for (uint32_t type = 0; type < sizeof types / sizeof types[0]; ++type) {
                ta_test_begin(pair);
                ta_ir *ir = &pair->ir;
                ta_body *body = &pair->tree.body;
                ta_program *program = body->program;
                pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                    .result_type = operation ? TA_RECORD : TA_NUMBER};
                body->function = &pair->function;
                program->functions = &pair->function;
                program->function_count = 1;
                program->target = TA_TINYSCRIPT_TARGET_WASM;
                ir->program = program;
                ir->function = &pair->function;
                ir->result = pair->function.result_type;
                uint32_t value = type == 0 ? ta_test_local(ir, 0, TA_DYNAMIC) : type == 1 ?
                    ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = 2}) :
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = types[type]});
                value = ta_ir_box(ir, value, 0);
                uint32_t root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = operation ? TA_INTRINSIC_OBJECT_DEFINE : TA_INTRINSIC_VALUE_TO_NUMBER,
                    .type = ir->result});
                if (operation)
                    ta_ir_attach(ir, root, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_RECORD}));
                ta_ir_attach(ir, root, value);
                if (operation)
                    ta_ir_attach(ir, root, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = 0, .type = TA_DYNAMIC}));
                bool emitted = ta_ir_prepare(ir, &root, false);
                ta_continuation_piece piece = {0};
                if (leaf)
                    emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                        ta_ir_select_continuation(ir, body, &piece);
                else emitted = emitted && ta_ir_emit_code(ir, body, root);
                const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                bool found = false;
                if (emitted && selected)
                    for (uint32_t index = 0; index < selected->plan.count; ++index) {
                        if (selected->plan.steps[index].node != root) continue;
                        found = true;
                        passed &= selected->selected[index].nonreentrant == (type == 1 || type == 2);
                    }
                passed &= emitted && found;
                ta_ir_end(ir);
            }
    if (!passed) fprintf(stderr, "ir-test: selected reentry proofs failed\n");
    return passed;
}

/* A predicted slot is only a hint. Only an unexposed, freshly constructed
 * literal with the requested own data field proves a callback-free read.
 * Exercise the boxed forms representation selects, through both selectors. */
static bool ta_test_data_read_selection(ta_test_pair *pair)
{
    enum { FRESH, SINGLE, MISSING, UNKNOWN, ALIASED, KEY_HOOK, KEY_LOCAL, KEY_EFFECT,
        GETTER, PROTOTYPE, MUTATED, BAD_LAYOUT, NO_LAYOUT, LINKED, SCENARIOS };
    static const uint32_t operations[] = {TA_INTRINSIC_VALUE_READ_FIELD, TA_INTRINSIC_OBJECT_READ_FIELD,
        TA_INTRINSIC_PROPERTY_READ, TA_INTRINSIC_SHAPE_READ};
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t operation = 0; operation < sizeof operations / sizeof operations[0]; ++operation)
            for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
                ta_test_begin(pair);
                ta_ir *ir = &pair->ir;
                ta_body *body = &pair->tree.body;
                ta_program *program = body->program;
                program->target = TA_TINYSCRIPT_TARGET_WASM;
                program->data = (ta_buffer){pair->hand.code_bytes, sizeof pair->hand.code_bytes, 0};
                ta_reserve_literals(program, TA_TEST_TEXT);
                ta_place place = ta_test_place;
                uint32_t names[3] = {0};
                static const char *const fields[] = {"status", "total", "missing"};
                bool emitted = true;
                for (uint32_t index = 0; index < 3; ++index)
                    emitted &= ta_intern_string((ta_emitter){&place, body}, (ta_string_request){.literal = {
                        .kind = TA_WORD, .text = ta_text(fields[index])}}, &names[index]);
                uint32_t count = scenario == SINGLE ? 1u : 2u;
                ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + count * sizeof *layout->names,
                    _Alignof(ta_image_layout));
                if (layout == NULL) return false;
                *layout = (ta_image_layout){.count = count};
                for (uint32_t index = 0; index < count; ++index) layout->names[index] = names[index];
                program->layouts = scenario == NO_LAYOUT ? NULL : layout;
                program->linked = scenario == LINKED;
                pair->function = (ta_function){.parameter_count = 2, .parameter_types = {TA_RECORD, TA_DYNAMIC},
                    .local_count = 1, .local_types = {TA_RECORD}, .result_type = TA_DYNAMIC};
                body->function = &pair->function;
                program->functions = &pair->function;
                program->function_count = 1;
                ir->program = program;
                ir->function = &pair->function;
                ir->result = TA_DYNAMIC;
                uint32_t receiver = ta_test_local(ir, 0, TA_RECORD);
                if (scenario != UNKNOWN) {
                    receiver = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                        .intrinsic = TA_ALL_INTRINSICS + count - 1u, .type = TA_RECORD});
                    ta_ir_attach(ir, receiver, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                        .i32 = scenario == BAD_LAYOUT ? 1 : 0, .type = TA_BOOLEAN}));
                    for (uint32_t index = 0; index < count; ++index)
                        ta_ir_attach(ir, receiver, ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                            .i64 = ta_ir_double_bits(42), .type = TA_DYNAMIC}));
                }
                if (scenario == ALIASED)
                    receiver = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                        .local = 2, .variable = TA_RECORD, .value = receiver});
                if (scenario == GETTER || scenario == PROTOTYPE || scenario == MUTATED) {
                    uint32_t arguments[] = {receiver, ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                        .i32 = (int32_t)names[count - 1u], .type = TA_STRING}), 0), ta_test_local(ir, 1, TA_DYNAMIC)};
                    receiver = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = scenario == GETTER ?
                        TA_INTRINSIC_CLASS_METHOD : scenario == PROTOTYPE ? TA_INTRINSIC_OBJECT_LITERAL_PROTO :
                        TA_INTRINSIC_OBJECT_DEFINE, .type = TA_RECORD, .arguments = {arguments, 3}});
                    if (scenario == GETTER)
                        ta_ir_attach(ir, receiver, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                            .i32 = TA_METHOD_LITERAL | TA_METHOD_GET, .type = TA_BOOLEAN}));
                }
                uint32_t key = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                    .i32 = (int32_t)names[scenario == MISSING ? 2u : count - 1u], .type = TA_STRING});
                uint32_t effect = 0;
                if (scenario == KEY_EFFECT) {
                    effect = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                        .intrinsic = TA_INTRINSIC_VALUE_TO_STRING, .type = TA_STRING,
                        .arguments = {(uint32_t[]){ta_test_local(ir, 1, TA_DYNAMIC)}, 1}});
                    key = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_STRING, .body = {(uint32_t[]){
                        ta_ir_drop(ir, (ta_ir_drop_fields){.value = effect}), key}, 2}});
                }
                if (operations[operation] == TA_INTRINSIC_PROPERTY_READ) {
                    if (scenario == KEY_LOCAL) key = ta_test_local(ir, 1, TA_DYNAMIC);
                    else if (scenario == KEY_HOOK) key = ta_ir_box(ir, ta_test_local(ir, 0, TA_RECORD), 0);
                    else key = ta_ir_box(ir, key, 0);
                }
                if (operations[operation] != TA_INTRINSIC_OBJECT_READ_FIELD) receiver = ta_ir_box(ir, receiver, 0);
                uint32_t root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = operations[operation], .type = TA_DYNAMIC, .arguments = {(uint32_t[]){receiver, key}, 2}});
                if (operations[operation] == TA_INTRINSIC_SHAPE_READ)
                    ta_ir_attach(ir, root, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN}));
                emitted &= ta_ir_prepare(ir, &root, false);
                ta_continuation_piece piece = {0};
                if (leaf)
                    emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                        ta_ir_select_continuation(ir, body, &piece);
                else emitted = emitted && ta_ir_emit_code(ir, body, root);
                const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                bool found = false, effect_found = effect == 0;
                bool expected = scenario == FRESH || scenario == SINGLE || scenario == KEY_EFFECT ||
                    ((scenario == KEY_LOCAL || scenario == KEY_HOOK) && operations[operation] != TA_INTRINSIC_PROPERTY_READ);
                if (emitted && selected)
                    for (uint32_t index = 0; index < selected->plan.count; ++index) {
                        if (effect && selected->plan.steps[index].node == effect) {
                            effect_found = true;
                            passed &= !selected->selected[index].nonreentrant;
                        }
                        if (selected->plan.steps[index].node != root) continue;
                        found = true;
                        if (selected->selected[index].nonreentrant != expected) {
                            fprintf(stderr, "ir-test: data read selector %u operation %u scenario %u proof mismatch\n",
                                leaf, operation, scenario);
                            passed = false;
                        }
                    }
                passed &= emitted && found && effect_found;
                ta_ir_end(ir);
            }
    if (!passed) fprintf(stderr, "ir-test: selected own data read proofs failed\n");
    return passed;
}

/* A coercing producer can reenter, but its successful primitive result cannot
 * reenter again in a consumer. A tee preserves that result, not a fact about
 * later reads of the local. Property and cell reads remain unknown. */
static bool ta_test_primitive_results(ta_test_pair *pair)
{
    static const uint16_t producers[] = {
        TA_INTRINSIC_VALUE_ADD, TA_INTRINSIC_VALUE_ARITHMETIC, TA_INTRINSIC_VALUE_BIT_NOT,
        TA_INTRINSIC_VALUE_NEGATE, TA_INTRINSIC_VALUE_UPDATE,
        TA_INTRINSIC_PROPERTY_READ, TA_INTRINSIC_CELL_READ
    };
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t tee = 0; tee < 2; ++tee)
            for (size_t scenario = 0; scenario < sizeof producers / sizeof *producers; ++scenario) {
                ta_test_begin(pair);
                ta_ir *ir = &pair->ir;
                ta_body *body = &pair->tree.body;
                ta_program *program = body->program;
                pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                    .local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_NUMBER};
                body->function = &pair->function;
                program->functions = &pair->function;
                program->function_count = 1;
                program->target = TA_TINYSCRIPT_TARGET_WASM;
                ir->program = program;
                ir->function = &pair->function;
                ir->result = TA_NUMBER;
                uint16_t intrinsic = producers[scenario];
                uint8_t signature = ta_intrinsics[intrinsic].type;
                uint32_t producer = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = intrinsic, .type = TA_DYNAMIC});
                for (uint32_t argument = 0; argument < ta_signatures[signature].count; ++argument) {
                    uint8_t lane = ta_signatures[signature].arguments[argument];
                    ta_ir_attach(ir, producer, lane == TA_I64 ? ta_test_local(ir, 0, TA_DYNAMIC) :
                        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN}));
                }
                uint32_t value = tee ? ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                    .local = 1, .variable = TA_DYNAMIC, .value = producer}) : producer;
                uint32_t root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = TA_INTRINSIC_VALUE_TO_NUMBER, .type = TA_NUMBER, .arguments = {&value, 1}});
                bool emitted = ta_ir_prepare(ir, &root, false);
                ta_continuation_piece piece = {0};
                if (leaf)
                    emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                        ta_ir_select_continuation(ir, body, &piece);
                else emitted = emitted && ta_ir_emit_code(ir, body, root);
                const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                bool found = false, checked = emitted;
                if (emitted && selected)
                    for (uint32_t index = 0; index < selected->plan.count; ++index) {
                        if (selected->plan.steps[index].node == producer)
                            checked &= !selected->selected[index].nonreentrant;
                        if (selected->plan.steps[index].node != root) continue;
                        found = true;
                        checked &= selected->selected[index].nonreentrant == (scenario < 5);
                    }
                checked &= found;
                if (!checked) fprintf(stderr, "ir-test: primitive producer %u tee %u leaf %u failed\n",
                    intrinsic, tee, leaf);
                passed &= checked;
                ta_ir_end(ir);
            }
    return passed;
}

/* Constant guest callees keep their table slot through either selector, even
 * when the call uses a generic dispatch ABI. Unknown callees and references
 * into a linked module must keep the general dispatch edge. */
static bool ta_test_guest_selection(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t scenario = 0; scenario < 4; ++scenario) {
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            ta_body *body = &pair->tree.body;
            ta_program *program = body->program;
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                .result_type = TA_DYNAMIC};
            body->function = &pair->function;
            program->target = TA_TINYSCRIPT_TARGET_WASM;
            program->linked = scenario == 3;
            program->functions = &pair->function;
            program->function_count = 1;
            ir->program = program;
            ir->function = &pair->function;
            ir->result = TA_DYNAMIC;
            uint32_t callee = scenario == 0 ? ta_test_local(ir, 0, TA_DYNAMIC) : scenario == 1 ?
                ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                    .i64 = ta_tag_prefix(TA_FUNCTION) | TA_FIRST_GUEST_SLOT, .type = TA_DYNAMIC}) :
                ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                    .i32 = TA_FIRST_GUEST_SLOT, .type = TA_FUNCTION}), 0);
            uint32_t operands[] = {ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}), callee};
            uint32_t root = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .arguments = {operands, 2}});
            bool emitted = ta_ir_prepare(ir, &root, false);
            ta_continuation_piece piece = {0};
            if (leaf)
                emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                    ta_ir_select_continuation(ir, body, &piece);
            else emitted = emitted && ta_ir_emit_code(ir, body, root);
            const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
            bool found = false;
            if (emitted && selected)
                for (uint32_t index = 0; index < selected->plan.count; ++index) {
                    if (selected->plan.steps[index].node != root) continue;
                    found = true;
                    passed &= selected->selected[index].guest_slot ==
                        (scenario == 1 || scenario == 2 ? TA_FIRST_GUEST_SLOT : 0u);
                    passed &= selected->selected[index].resolved != NULL;
                }
            passed &= emitted && found;
            ta_ir_end(ir);
        }
    if (!passed) fprintf(stderr, "ir-test: selected guest callee proof failed\n");
    return passed;
}

/* A frontend's fact belongs to the producer, not its numeric operands. The
 * prepared dispatch retains it through representation and optimization, before
 * either backend is chosen. Both WASM selectors must use that retained fact,
 * even when the producer annotation is no longer available to reconstruct it. */
static bool ta_test_callable_preparation(ta_test_pair *pair)
{
    enum { KNOWN, UNKNOWN, REVOKED, LINKED, CLONED, LOCAL, INVALID, SCENARIOS };
    static const uint32_t operations[] = {TA_INTRINSIC_CELL_READ, TA_INTRINSIC_VALUE_READ_FIELD,
        TA_INTRINSIC_OBJECT_READ_FIELD, TA_INTRINSIC_PROPERTY_READ, TA_INTRINSIC_SHAPE_READ};
    /* The old layout, with the single target word: aliasing it must not grow a node. */
    struct ta_test_node_layout {
        uint64_t bits;
        uint32_t parent, first, last, next, index, target, site;
        uint8_t kind, type, opcode, variable;
    };
    _Static_assert(sizeof(ta_ir_node) == sizeof(struct ta_test_node_layout), "callable facts must not grow nodes");
    _Static_assert(offsetof(ta_ir_node, target) == offsetof(ta_ir_node, callable_slot), "callable slot aliases target");
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t optimize = 0; optimize < 2; ++optimize)
            for (uint32_t operation = 0; operation < sizeof operations / sizeof operations[0]; ++operation)
                for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
                    ta_test_begin(pair);
                    ta_ir *ir = &pair->ir;
                    ta_body *body = &pair->tree.body;
                    ta_program *program = body->program;
                    pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_RECORD},
                        .local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC};
                    body->function = ir->function = &pair->function;
                    ir->program = program;
                    ir->result = TA_DYNAMIC;
                    program->functions = &pair->function;
                    program->function_count = 1;
                    program->target = optimize ? TA_TINYSCRIPT_TARGET_BYTECODE : TA_TINYSCRIPT_TARGET_WASM;
                    program->linked = scenario == LINKED;
                    uint32_t intrinsic = operations[operation];
                    uint32_t producer = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                        .intrinsic = intrinsic, .type = TA_DYNAMIC});
                    /* A large slot exceeds the node array; it must never be remapped or
                     * validated as a structural label. The same integer also occurs in
                     * unknown reads' operands, where it supplies no identity proof. */
                    uint32_t slot = TA_FIRST_GUEST_SLOT + 77u;
                    ir->nodes[producer].callable_slot = scenario == UNKNOWN ? 0 : scenario == INVALID ? UINT32_MAX : slot;
                    if (scenario == CLONED) producer = ta_ir_add(ir, ir->nodes[producer]);
                    ta_ir_attach(ir, producer, intrinsic == TA_INTRINSIC_CELL_READ ?
                        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)slot, .type = TA_BOOLEAN}) :
                        ta_test_local(ir, 0, TA_RECORD));
                    if (intrinsic != TA_INTRINSIC_CELL_READ) {
                        ta_ir_attach(ir, producer, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                            .i32 = (int32_t)slot, .type = TA_STRING}));
                        if (intrinsic == TA_INTRINSIC_SHAPE_READ)
                            ta_ir_attach(ir, producer, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN}));
                    }
                    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
                    uint32_t callee = producer;
                    if (scenario == LOCAL) {
                        ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){
                            .local = 1, .variable = TA_DYNAMIC, .value = producer}));
                        callee = ta_test_local(ir, 1, TA_DYNAMIC);
                    }
                    uint32_t operands[] = {ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                        .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}), callee};
                    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                        .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC, .arguments = {operands, 2}});
                    ta_ir_attach(ir, root, call);
                    ir->nodes[call].callable_slot = slot + 1u; /* Never an input fact. */
                    bool emitted = ta_ir_prepare(ir, &root, optimize != 0);
                    uint32_t expected = scenario == UNKNOWN || scenario == LINKED || scenario == INVALID ? 0 : slot;
                    bool checked = emitted && ir->nodes[call].callable_slot == expected && ta_ir_verify(ir, root);
                    if (scenario == REVOKED) {
                        /* Even an early refusal clears derived facts without erasing the
                         * frontend's producer fact. A later valid preparation recomputes. */
                        checked &= !ta_ir_prepare(ir, NULL, false) && ir->nodes[call].callable_slot == 0 &&
                            ir->nodes[producer].callable_slot == slot;
                        ir->nodes[producer].callable_slot = 0;
                        emitted = ta_ir_prepare(ir, &root, optimize != 0);
                        expected = 0;
                        checked &= emitted && ir->nodes[call].callable_slot == 0;
                    } else if (scenario == KNOWN) {
                        /* Erase only the redundant input annotation, not the operation
                         * or prepared dispatch proof. Selection cannot rediscover it. */
                        ir->nodes[producer].callable_slot = 0;
                    }
                    program->target = TA_TINYSCRIPT_TARGET_WASM;
                    ta_continuation_piece piece = {0};
                    if (leaf)
                        emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                            ta_ir_select_continuation(ir, body, &piece);
                    else emitted = emitted && ta_ir_emit_code(ir, body, root);
                    const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                    bool found = false;
                    if (emitted && selected != NULL)
                        for (uint32_t index = 0; index < selected->plan.count; ++index) {
                            if (selected->plan.steps[index].node != call) continue;
                            found = true;
                            checked &= selected->selected[index].guest_slot == expected &&
                                selected->selected[index].resolved != NULL;
                        }
                    checked &= emitted && found;
                    if (!checked) fprintf(stderr, "ir-test: callable preparation operation %u scenario %u leaf %u optimize %u failed\n",
                        operation, scenario, leaf, optimize);
                    passed &= checked;
                    ta_ir_end(ir);
                }
    return passed;
}

/* These are dispatch's actual receiver/callee operands, not its eventual table
 * index. Closure handles are not slots. A local proof needs an executed store,
 * not merely a matching initializer somewhere in the tree. */
static bool ta_test_guest_identities(ta_test_pair *pair)
{
    enum { CLOSURE, CAPTURE, TEE, LOCAL, COPY, MUTATED, CONDITIONAL, LATE,
        GLOBAL, CELL, WRONG_TAG, HANDLE, UNKNOWN_SLOT, LINKED, BRANCH_EXIT,
        SERIES, ROUNDTRIP, TEE_MUTATED, RECEIVER, LOOP_LATE, PARTIAL, SHADOW, BUDGET, CASES };
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t optimize = 0; optimize < 2; ++optimize)
            for (uint32_t abi = 0; abi < 3; ++abi)
                for (uint32_t scenario = 0; scenario < CASES; ++scenario) {
                    /* Keep the adversarial predecessor shape: optimization
                     * would flatten the sequences whose proof is bounded. */
                    if (scenario == BUDGET && optimize) continue;
                    ta_test_begin(pair);
                    ta_ir *ir = &pair->ir;
                    ta_body *body = &pair->tree.body;
                    ta_program *program = body->program;
                    pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                        .local_count = 2, .local_types = {TA_DYNAMIC, TA_DYNAMIC}, .result_type = TA_DYNAMIC};
                    body->function = &pair->function;
                    program->target = TA_TINYSCRIPT_TARGET_WASM;
                    program->functions = &pair->function;
                    program->function_count = 1;
                    program->arity = 3;
                    program->linked = scenario == LINKED;
                    ir->program = program;
                    ir->function = scenario == PARTIAL ? NULL : &pair->function;
                    ir->result = TA_DYNAMIC;
                    uint32_t slot = scenario == UNKNOWN_SLOT ? ta_ir_unary(ir, (ta_ir_unary_fields){
                        .opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_BOOLEAN,
                        .operand = ta_test_local(ir, 0, TA_DYNAMIC)}) :
                        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_FIRST_GUEST_SLOT, .type = TA_BOOLEAN});
                    uint32_t closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                        .intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
                        .arguments = {(uint32_t[]){slot,
                            ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                                .i32 = scenario == CAPTURE ? 1 : 0, .type = TA_BOOLEAN})}, 2}});
                    if (scenario == CAPTURE) {
                        uint32_t cell = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                            .intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN,
                            .arguments = {(uint32_t[]){ta_test_local(ir, 0, TA_DYNAMIC)}, 1}});
                        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                            .intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE, .type = TA_FUNCTION,
                            .arguments = {(uint32_t[]){closure, cell}, 2}});
                    }
                    uint32_t callee = ta_ir_box(ir, closure, 0);
                    uint32_t root = scenario == LOOP_LATE ? ta_ir_loop(ir, (ta_ir_loop_fields){.type = TA_DYNAMIC}) :
                        ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC});
                    uint32_t late_store = 0;
                    if ((scenario >= LOCAL && scenario <= LATE) || scenario == BRANCH_EXIT ||
                        scenario == LOOP_LATE || scenario == PARTIAL || scenario == BUDGET) {
                        uint32_t store = ta_ir_local_set(ir, (ta_ir_local_set_fields){
                            .local = 1, .variable = TA_DYNAMIC, .value = callee});
                        if (scenario == CONDITIONAL)
                            store = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID,
                                .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64,
                                    .type = TA_BOOLEAN, .operand = ta_test_local(ir, 0, TA_DYNAMIC)}),
                                .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&store, 1}})});
                        if (scenario == BRANCH_EXIT) {
                            uint32_t block = ta_ir_block(ir, (ta_ir_block_fields){.type = TA_VOID});
                            ta_ir_attach(ir, block, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = block,
                                .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64,
                                    .type = TA_BOOLEAN, .operand = ta_test_local(ir, 0, TA_DYNAMIC)})}));
                            ta_ir_attach(ir, block, store);
                            store = block;
                        }
                        /* Lowering keeps declaration statements in their own sequences. */
                        store = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&store, 1}});
                        if (scenario == BUDGET)
                            for (uint32_t depth = 0; depth < 64; ++depth)
                                store = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&store, 1}});
                        callee = ta_test_local(ir, 1, TA_DYNAMIC);
                        if (scenario == LATE || scenario == LOOP_LATE) late_store = store;
                        else ta_ir_attach(ir, root, store);
                        if (scenario == COPY) {
                            uint32_t copy = ta_ir_local_set(ir, (ta_ir_local_set_fields){
                                .local = 2, .variable = TA_DYNAMIC, .value = callee});
                            ta_ir_attach(ir, root, ta_ir_sequence(ir, (ta_ir_sequence_fields){
                                .type = TA_VOID, .body = {&copy, 1}}));
                            callee = ta_test_local(ir, 2, TA_DYNAMIC);
                        }
                        if (scenario == MUTATED)
                            ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){
                                .local = 1, .variable = TA_DYNAMIC, .value = ta_test_local(ir, 0, TA_DYNAMIC)}));
                    }
                    if (scenario == BUDGET)
                        for (uint32_t depth = 0; depth < 64; ++depth)
                            callee = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
                                .body = {(uint32_t[]){ta_ir_drop(ir, (ta_ir_drop_fields){
                                    .value = ta_test_local(ir, 0, TA_DYNAMIC)}), callee}, 2}});
                    if (scenario == SERIES)
                        callee = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
                            .body = {(uint32_t[]){ta_ir_drop(ir, (ta_ir_drop_fields){
                                .value = ta_test_local(ir, 0, TA_DYNAMIC)}), callee}, 2}});
                    if (scenario == ROUNDTRIP)
                        callee = ta_ir_box(ir, ta_ir_unary(ir, (ta_ir_unary_fields){
                            .opcode = TA_IR_OP_I32_WRAP_I64, .type = TA_FUNCTION, .operand = callee}), 0);
                    if (scenario == TEE || scenario == TEE_MUTATED)
                        callee = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                            .local = 1, .variable = TA_DYNAMIC, .value = callee});
                    if (scenario == SHADOW) {
                        uint32_t shadow = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                            .local = 1, .variable = TA_DYNAMIC, .value = callee});
                        uint32_t cell = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                            .intrinsic = TA_INTRINSIC_CELL_NEW, .type = TA_BOOLEAN, .arguments = {&shadow, 1}});
                        ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = cell}));
                        callee = ta_test_local(ir, 1, TA_DYNAMIC);
                    }
                    if (scenario == GLOBAL) callee = ta_ir_global_get(ir, (ta_ir_global_get_fields){.global = 0, .type = TA_DYNAMIC});
                    if (scenario == CELL)
                        callee = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                            .intrinsic = TA_INTRINSIC_CELL_READ, .type = TA_DYNAMIC,
                            .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 1, .type = TA_BOOLEAN})}, 1}});
                    if (scenario == WRONG_TAG)
                        callee = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                            .i32 = TA_FIRST_GUEST_SLOT, .type = TA_RECORD}), 0);
                    if (scenario == HANDLE)
                        callee = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = -1, .type = TA_FUNCTION}), 0);
                    uint32_t arguments[6] = {ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                        .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}), callee};
                    if (scenario == RECEIVER) {
                        arguments[0] = callee;
                        arguments[1] = ta_test_local(ir, 0, TA_DYNAMIC);
                    }
                    uint32_t count = abi == 2 ? 6u : abi == 1 ? 5u : scenario == TEE_MUTATED ? 3u : 2u;
                    for (uint32_t index = 2; index < count; ++index)
                        arguments[index] = index == 5 ? ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN}) :
                            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
                    if (scenario == TEE_MUTATED)
                        arguments[2] = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC,
                            .body = {(uint32_t[]){ta_ir_local_set(ir, (ta_ir_local_set_fields){
                                .local = 1, .variable = TA_DYNAMIC, .value = ta_test_local(ir, 0, TA_DYNAMIC)}), arguments[2]}, 2}});
                    uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
                        .definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
                        .frame = abi == 2 ? TA_IR_CALL_FRAME : TA_IR_CALL_ARGUMENTS, .arguments = {arguments, count}});
                    if (late_store) {
                        ta_ir_attach(ir, root, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}));
                        ta_ir_attach(ir, root, late_store);
                        if (scenario == LOOP_LATE)
                            ta_ir_attach(ir, root, ta_ir_br_if(ir, (ta_ir_br_if_fields){.label = root,
                                .condition = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64,
                                    .type = TA_BOOLEAN, .operand = ta_test_local(ir, 0, TA_DYNAMIC)})}));
                        ta_ir_attach(ir, root, ta_test_local(ir, 1, TA_DYNAMIC));
                    } else ta_ir_attach(ir, root, call);
                    bool emitted = ta_ir_prepare(ir, &root, optimize != 0);
                    ta_continuation_piece piece = {0};
                    if (leaf)
                        emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                            ta_ir_select_continuation(ir, body, &piece);
                    else emitted = emitted && ta_ir_emit_code(ir, body, root);
                    const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                    bool found = false;
                    if (emitted && selected)
                        for (uint32_t index = 0; index < selected->plan.count; ++index) {
                            if (selected->plan.steps[index].node != call) continue;
                            found = true;
                            bool known = scenario <= COPY || scenario == SERIES || scenario == ROUNDTRIP ||
                                scenario == TEE_MUTATED || scenario == SHADOW;
                            uint32_t expected = known ? TA_FIRST_GUEST_SLOT : 0;
                            bool checked = selected->selected[index].guest_slot == expected;
                            if (!checked) fprintf(stderr, "ir-test: guest identity %u leaf %u optimize %u ABI %u: %u expected %u\n",
                                scenario, leaf, optimize, abi, selected->selected[index].guest_slot, expected);
                            passed &= checked;
                        }
                    if (!emitted || !found) fprintf(stderr, "ir-test: guest identity %u leaf %u optimize %u ABI %u: %s\n",
                        scenario, leaf, optimize, abi, emitted ? "missing dispatch" : "selection failed");
                    passed &= emitted && found;
                    ta_ir_end(ir);
                }
    return passed;
}

/* A short recursion graph is retryable, unlike a format limit or missing
 * selected callee. Failed graph allocations release everything they took. */
static bool ta_test_wasm_link_outcomes(ta_test_pair *pair)
{
    ta_test_reset(&pair->tree);
    ta_program *program = &pair->tree.program;
    uint8_t code = TA_OP_END;
    ta_function function = {.code = {&code, 1}};
    ta_continuation_step step = {.kind = TA_IR_CALL_INDIRECT};
    ta_continuation_selection selection = {0};
    ta_continuation_piece piece = {.plan = {.count = 1, .steps = &step}, .selected = &selection};
    ta_frame_live live = {.code = function.code, .pieces = &piece};
    program->functions = &function;
    program->function_count = 1;
    program->frame_liveness = &live;
    ta_arena *arena = program->scratch;
    size_t capacity = arena->capacity, mark = arena->used;
    arena->capacity = mark;
    bool passed = ta_wasm_link(program) == TA_WASM_LINK_FULL && arena->used == mark;
    arena->capacity = mark + 64;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_FULL && arena->used == mark;
    arena->capacity = capacity;
    passed &= ta_wasm_link(program) == TA_WASM_LINKED && arena->used == mark;
    step.kind = TA_IR_CALL_DEFINITION;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_INVALID && arena->used == mark;
    uint32_t target = 2;
    selection.resolved = &target;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_INVALID && arena->used == mark;
    step.kind = TA_IR_CALL_INDIRECT;
    program->table_count = 1;
    piece.plan.count = UINT32_MAX;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_GRAPH_LIMIT && arena->used == mark;
    program->table_count = 0;
    piece.plan.count = 1;
    program->intrinsic_count = (1u << 14) - 2u;
    passed &= ta_wasm_link(program) == TA_WASM_LINKED;
    ++program->intrinsic_count;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_TARGET_LIMIT;
    program->function_count = UINT32_MAX;
    program->intrinsic_count = 1;
    passed &= ta_wasm_link(program) == TA_WASM_LINK_TARGET_LIMIT;
    if (!passed) fprintf(stderr, "ir-test: WebAssembly link outcomes or workspace retry failed\n");
    return passed;
}

/* The precise guest edge decides cycles, while the actual adapter still lies
 * on the scheduler path. Omitting the latter can nest a settle at each mixed
 * tail/non-tail transfer; using only it invents a cycle for an acyclic callee. */
static bool ta_test_guest_recursion(ta_test_pair *pair)
{
    enum { TAIL, NESTED, ACYCLIC, SCENARIOS };
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        ta_program *program = &pair->tree.program;
        uint8_t code[3] = {0};
        ta_function functions[3] = {0};
        for (uint32_t index = 0; index < 3; ++index) functions[index].code = (ta_bytes){code + index, 1};
        uint32_t adapter = 1;
        ta_continuation_step steps[] = {{.kind = TA_IR_CALL_DEFINITION}, {.kind = TA_IR_CALL_INDIRECT}};
        ta_continuation_selection selections[] = {
            {.resolved = &adapter, .guest_slot = TA_FIRST_GUEST_SLOT + (scenario == ACYCLIC ? 1u : 0u),
                .tail = scenario == TAIL}, {.tail = true}};
        ta_continuation_piece pieces[] = {
            {.plan = {.count = 1, .steps = steps}, .selected = selections, .callback_inventory = true},
            {.plan = {.count = 1, .steps = steps + 1}, .selected = selections + 1, .callback_inventory = true},
            {.callback_inventory = true}};
        ta_frame_live leaf = {.code = functions[2].code, .pieces = pieces + 2};
        ta_frame_live dispatch = {.previous = &leaf, .code = functions[1].code, .pieces = pieces + 1};
        ta_frame_live caller = {.previous = &dispatch, .code = functions[0].code, .pieces = pieces};
        program->functions = functions;
        program->function_count = 3;
        program->frame_liveness = &caller;
        program->table_count = TA_FIRST_GUEST_SLOT + 2u;
        program->table_functions = ta_allocate(program->scratch,
            (size_t)program->table_count * sizeof *program->table_functions, _Alignof(uint32_t));
        if (program->table_functions == NULL) return false;
        ta_zero(program->table_functions, (size_t)program->table_count * sizeof *program->table_functions);
        program->table_functions[TA_FIRST_GUEST_SLOT] = 1;
        program->table_functions[TA_FIRST_GUEST_SLOT + 1u] = 3;
        bool linked = (ta_wasm_link(program) == TA_WASM_LINKED);
        passed &= linked && functions[0].recursive_activation == (scenario == NESTED) &&
            functions[1].recursive_activation == (scenario == NESTED) && !functions[2].recursive_activation;
        ta_ir_end(&pair->ir);
    }
    if (!passed) fprintf(stderr, "ir-test: precise guest cycles or physical adapter reachability failed\n");
    return passed;
}

/* A saved caller schedules a raw tail callee when that callee has a pending
 * non-tail path into saved code. Its other branch may tail-call a saved body:
 * entering the raw callee without a scheduler record would nest a settle on
 * every such visit. A wholly tail-only bridge must retain its engine path. */
static bool ta_test_scheduler_tail_bridges(ta_test_pair *pair)
{
    enum { TAIL_ONLY, PENDING, NONTAIL, SCENARIOS };
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        ta_program *program = &pair->tree.program;
        uint8_t code[3] = {0};
        ta_function functions[] = {{.code = {code, 1}, .async = true},
            {.code = {code + 1, 1}}, {.code = {code + 2, 1}, .async = true}};
        uint32_t targets[] = {1, 2, 2};
        ta_continuation_step steps[] = {{.kind = TA_IR_CALL_DEFINITION},
            {.kind = TA_IR_CALL_DEFINITION}, {.kind = TA_IR_CALL_DEFINITION}};
        ta_continuation_selection selected[] = {
            {.resolved = targets, .tail = scenario != NONTAIL},
            {.resolved = targets + 1, .tail = true},
            {.resolved = targets + 2}};
        ta_continuation_piece pieces[] = {
            {.plan = {.count = 1, .steps = steps}, .selected = selected, .callback_inventory = true},
            {.plan = {.count = scenario == TAIL_ONLY ? 1u : 2u, .steps = steps + 1},
                .selected = selected + 1, .callback_inventory = true}, {.callback_inventory = true}};
        ta_frame_live last = {.code = functions[2].code, .pieces = pieces + 2};
        ta_frame_live bridge = {.previous = &last, .code = functions[1].code, .pieces = pieces + 1};
        ta_frame_live caller = {.previous = &bridge, .code = functions[0].code, .pieces = pieces};
        program->functions = functions;
        program->function_count = 3;
        program->frame_liveness = &caller;
        bool checked = ta_wasm_link(program) == TA_WASM_LINKED &&
            functions[1].recursive_activation == (scenario != TAIL_ONLY) &&
            functions[1].suspending_path;
        if (!checked) fprintf(stderr, "ir-test: scheduler tail bridge scenario %u failed\n", scenario);
        passed &= checked;
        ta_ir_end(&pair->ir);
    }
    return passed;
}

/* Reference exposure comes from actual selected operands, in both selectors.
 * Even a tee used as the immediate callee stores a capability elsewhere. */
static bool ta_test_callback_selection(ta_test_pair *pair)
{
    enum { DIRECT, BOXED, RETURNED, STORED, ARGUMENT, CLOSURE, UNKNOWN_CLOSURE, SCENARIOS };
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            ta_program *program = &pair->tree.program;
            ta_body *body = &pair->tree.body;
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_BOOLEAN},
                .local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC};
            program->functions = &pair->function;
            program->function_count = 1;
            program->target = TA_TINYSCRIPT_TARGET_WASM;
            body->function = ir->function = &pair->function;
            ir->program = program;
            ir->result = TA_DYNAMIC;
            uint32_t reference;
            if (scenario == CLOSURE || scenario == UNKNOWN_CLOSURE) {
                uint32_t operands[] = {scenario == CLOSURE ?
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_FIRST_GUEST_SLOT, .type = TA_BOOLEAN}) :
                    ta_test_local(ir, 0, TA_BOOLEAN),
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN})};
                reference = ta_ir_box(ir, ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION, .arguments = {operands, 2}}), 0);
            } else if (scenario == BOXED) {
                reference = ta_ir_box(ir, ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                    .i32 = TA_FIRST_GUEST_SLOT, .type = TA_FUNCTION}), 0);
            } else reference = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                .i64 = ta_tag_prefix(TA_FUNCTION) | TA_FIRST_GUEST_SLOT, .type = TA_DYNAMIC});
            if (scenario == STORED)
                reference = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                    .local = 1, .variable = TA_DYNAMIC, .value = reference});
            uint32_t root = reference;
            if (scenario <= BOXED || scenario == STORED || scenario == ARGUMENT) {
                uint32_t operands[] = {ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                    .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}),
                    scenario == ARGUMENT ? ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                        .i64 = ta_tag_prefix(TA_FUNCTION) | (TA_FIRST_GUEST_SLOT + 1u), .type = TA_DYNAMIC}) : reference,
                    reference};
                root = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
                    .type = TA_DYNAMIC, .arguments = {operands, scenario == ARGUMENT ? 3u : 2u}});
            }
            bool emitted = ta_ir_prepare(ir, &root, false);
            ta_continuation_piece piece = {0};
            if (leaf)
                emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                    ta_ir_select_continuation(ir, body, &piece);
            else emitted = emitted && ta_ir_emit_code(ir, body, root);
            const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
            uint32_t exposed = 0;
            if (emitted && selected != NULL)
                for (uint32_t index = 0; index < selected->plan.count; ++index) {
                    if (selected->plan.steps[index].kind == TA_IR_CALL_DEFINITION) continue;
                    uint32_t slot = selected->selected[index].callback_slot;
                    if (slot) exposed = slot;
                }
            uint32_t expected = scenario <= BOXED ? 0u : scenario == UNKNOWN_CLOSURE ? UINT32_MAX : TA_FIRST_GUEST_SLOT;
            bool checked = emitted && selected != NULL && selected->callback_inventory && exposed == expected;
            if (!checked) fprintf(stderr, "ir-test: callback exposure scenario %u leaf %u failed (%u != %u)\n",
                scenario, leaf, exposed, expected);
            passed &= checked;
            ta_ir_end(ir);
        }
    return passed;
}

/* Boxing supplies the callable tag even when its raw i32 payload has no
 * function annotation. Unknown raw payloads must revoke the inventory, but
 * ordinary typed function boxes already have their producers inventoried. */
static bool ta_test_callback_boxing(ta_test_pair *pair)
{
    enum { DIRECT, RETURNED, STORED, ARGUMENT, UNKNOWN, OTHER, TYPED, CLOSURE, SCENARIOS };
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t optimize = 0; optimize < 2; ++optimize)
            for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
                ta_test_begin(pair);
                ta_ir *ir = &pair->ir;
                ta_program *program = &pair->tree.program;
                ta_body *body = &pair->tree.body;
                uint8_t type = scenario == TYPED ? TA_FUNCTION : TA_BOOLEAN;
                pair->function = (ta_function){.parameter_count = 1, .parameter_types = {type},
                    .local_count = 1, .local_types = {TA_DYNAMIC}, .result_type = TA_DYNAMIC};
                program->functions = &pair->function;
                program->function_count = 1;
                program->target = TA_TINYSCRIPT_TARGET_WASM;
                body->function = ir->function = &pair->function;
                ir->program = program;
                ir->result = TA_DYNAMIC;
                uint32_t payload = scenario == UNKNOWN || scenario == TYPED ? ta_test_local(ir, 0, type) :
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_FIRST_GUEST_SLOT, .type = TA_BOOLEAN});
                if (scenario == CLOSURE)
                    payload = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                        .intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
                        .arguments = {(uint32_t[]){payload, ta_ir_i32_const(ir,
                            (ta_ir_i32_const_fields){.type = TA_BOOLEAN})}, 2}});
                uint32_t reference = ta_ir_box_handle(ir, (ta_ir_box_handle_parameters){.value = payload,
                    .kind = scenario == OTHER ? TA_RECORD : TA_FUNCTION});
                if (scenario == STORED)
                    reference = ta_ir_local_tee(ir, (ta_ir_local_tee_fields){
                        .local = 1, .variable = TA_DYNAMIC, .value = reference});
                uint32_t root = reference;
                if (scenario == DIRECT || scenario == ARGUMENT) {
                    uint32_t operands[] = {ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                        .i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC}),
                        scenario == DIRECT ? reference : ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
                            .i64 = ta_tag_prefix(TA_FUNCTION) | (TA_FIRST_GUEST_SLOT + 1u), .type = TA_DYNAMIC}), reference};
                    root = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH,
                        .type = TA_DYNAMIC, .arguments = {operands, scenario == DIRECT ? 2u : 3u}});
                }
                bool emitted = ta_ir_prepare(ir, &root, optimize != 0);
                ta_continuation_piece piece = {0};
                if (leaf)
                    emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                        ta_ir_select_continuation(ir, body, &piece);
                else emitted = emitted && ta_ir_emit_code(ir, body, root);
                const ta_continuation_piece *selected = leaf ? &piece : body->pieces;
                uint32_t exposed = 0;
                if (emitted && selected != NULL)
                    for (uint32_t index = 0; index < selected->plan.count; ++index) {
                        if (selected->plan.steps[index].kind == TA_IR_CALL_DEFINITION) continue;
                        uint32_t slot = selected->selected[index].callback_slot;
                        if (slot == UINT32_MAX || !exposed) exposed = slot;
                    }
                uint32_t expected = scenario == UNKNOWN ? UINT32_MAX :
                    scenario == OTHER || scenario == TYPED || (scenario == DIRECT && optimize) ? 0u : TA_FIRST_GUEST_SLOT;
                bool checked = emitted && selected != NULL && selected->callback_inventory && exposed == expected;
                if (!checked) fprintf(stderr, "ir-test: callback boxing scenario %u leaf %u optimize %u failed (%u != %u)\n",
                    scenario, leaf, optimize, exposed, expected);
                passed &= checked;
                ta_ir_end(ir);
            }
    return passed;
}

/* One unexposed entry must not acquire a non-tail import cycle merely because
 * another entry is a callback. Incomplete and foreign inventories fall back;
 * exports and namespace descriptors are independent capability sources. */
static bool ta_test_callback_recursion(ta_test_pair *pair)
{
    enum { PRIVATE, EXPOSED, INCOMPLETE, UNKNOWN, EXPORTED, HOST_ARGUMENT, LINKED, BUILTINS, NAMESPACE, MISSING, SCENARIOS };
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        ta_program *program = &pair->tree.program;
        uint8_t code[3] = {0};
        ta_function functions[] = {{.code = {code, 1}}, {.code = {code + 1, 1}},
            {.code = {code + 2, scenario == MISSING ? 1u : 0u}}};
        ta_continuation_step steps[] = {{.kind = TA_IR_CALL_INDIRECT}, {.kind = TA_IR_I64_CONST}};
        ta_continuation_selection selected[] = {
            {.callback_slot = scenario == EXPOSED ? TA_FIRST_GUEST_SLOT : scenario == UNKNOWN ? UINT32_MAX : 0u},
            {.callback_slot = TA_FIRST_GUEST_SLOT + 1u}};
        ta_continuation_piece pieces[] = {
            {.plan = {.count = 1, .steps = steps}, .selected = selected, .callback_inventory = scenario != INCOMPLETE},
            {.plan = {.count = 1, .steps = steps + 1}, .selected = selected + 1, .callback_inventory = true}};
        ta_frame_live second = {.code = functions[1].code, .pieces = pieces + 1};
        ta_frame_live first = {.previous = &second, .code = functions[0].code, .pieces = pieces};
        program->functions = functions;
        program->function_count = 3;
        program->definitions = 2;
        program->frame_liveness = &first;
        program->linked = scenario == LINKED;
        program->builtins = scenario == BUILTINS;
        functions[0].exported = scenario == EXPORTED;
        functions[1].exported = scenario == HOST_ARGUMENT;
        functions[1].parameter_count = scenario == HOST_ARGUMENT ? 1u : 0u;
        ta_namespace_export item = {.function = 0};
        ta_namespace_plan plan = {.count = 1, .exports = &item};
        if (scenario == NAMESPACE) program->namespaces = &plan;
        program->table_count = TA_FIRST_GUEST_SLOT + 2u;
        program->table_functions = ta_allocate(program->scratch,
            (size_t)program->table_count * sizeof *program->table_functions, _Alignof(uint32_t));
        if (program->table_functions == NULL) return false;
        ta_zero(program->table_functions, (size_t)program->table_count * sizeof *program->table_functions);
        program->table_functions[TA_FIRST_GUEST_SLOT] = 1;
        program->table_functions[TA_FIRST_GUEST_SLOT + 1u] = 2;
        size_t mark = program->scratch->used;
        bool checked = ta_wasm_link(program) == TA_WASM_LINKED && program->scratch->used == mark &&
            functions[0].recursive_activation == (scenario != PRIVATE) &&
            !functions[1].recursive_activation;
        if (!checked) fprintf(stderr, "ir-test: callback recursion scenario %u failed\n", scenario);
        passed &= checked;
        ta_ir_end(&pair->ir);
    }
    return passed;
}

/* A multi-field literal's keys come from lowering's layout, for both named
 * properties and shorthand. Calls through native call/bind must not disappear
 * with implicit conversion callbacks. Unknown keys, globals and native
 * constructors other than the admitted conversions revoke the proof. */
static bool ta_test_closed_coercions(ta_test_pair *pair)
{
    enum { DATA, VALUE_OF, TO_STRING, CALL, BIND, COMPUTED, SHAPE_CALL, GLOBAL, EVAL, PROXY, EXPORTED, SCENARIOS };
    static const char *const names[] = {"lines", "valueOf", "toString", "call", "bind"};
    bool passed = true;
    for (uint32_t leaf = 0; leaf < 2; ++leaf)
        for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
            ta_test_begin(pair);
            ta_ir *ir = &pair->ir;
            ta_body *body = &pair->tree.body;
            ta_program *program = body->program;
            program->target = TA_TINYSCRIPT_TARGET_WASM;
            program->closed_coercions = program->closed_native_calls = true;
            program->code = pair->tree.code;
            program->data = (ta_buffer){pair->hand.code_bytes, sizeof pair->hand.code_bytes, 0};
            ta_reserve_literals(program, TA_TEST_TEXT);
            uint32_t first = 0, key = 0;
            ta_place place = ta_test_place;
            bool emitted = ta_intern_string((ta_emitter){&place, body},
                (ta_string_request){.literal = {.kind = TA_WORD, .text = ta_text("id")}}, &first) &&
                ta_intern_string((ta_emitter){&place, body}, (ta_string_request){.literal = {
                    .kind = TA_WORD, .text = ta_text(names[scenario == SHAPE_CALL ? CALL : scenario <= BIND ? scenario : DATA])}}, &key);
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                .exported = scenario == EXPORTED, .result_type = TA_DYNAMIC};
            body->function = &pair->function;
            program->functions = &pair->function;
            program->function_count = 1;
            ir->program = program;
            ir->result = TA_DYNAMIC;
            uint32_t root;
            if (scenario <= TO_STRING) {
                ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + 2u * sizeof *layout->names,
                    _Alignof(ta_image_layout));
                if (layout == NULL) return false;
                *layout = (ta_image_layout){.count = 2};
                layout->names[0] = first;
                layout->names[1] = key;
                program->layouts = layout;
                root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_ALL_INTRINSICS + 1u,
                    .type = TA_RECORD, .arguments = {(uint32_t[]){
                        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN}),
                        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_ir_double_bits(41), .type = TA_DYNAMIC}),
                        ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_FUNCTION) | TA_FIRST_GUEST_SLOT,
                            .type = TA_DYNAMIC})}, 3}});
                pair->function.result_type = TA_RECORD;
            } else if (scenario <= COMPUTED) {
                uint32_t operands[] = {ta_test_local(ir, 0, TA_DYNAMIC), scenario == COMPUTED ?
                    ta_test_local(ir, 0, TA_DYNAMIC) : ta_ir_i32_const(ir,
                        (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
                    ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_ir_double_bits(42), .type = TA_DYNAMIC})};
                root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){
                    .intrinsic = scenario == COMPUTED ? TA_INTRINSIC_PROPERTY_WRITE : TA_INTRINSIC_VALUE_READ_FIELD,
                    .type = TA_DYNAMIC, .arguments = {operands, scenario == COMPUTED ? 3u : 2u}});
            } else if (scenario == SHAPE_CALL) {
                uint32_t operands[] = {ta_test_local(ir, 0, TA_DYNAMIC), ta_ir_i32_const(ir,
                    (ta_ir_i32_const_fields){.i32 = (int32_t)key, .type = TA_STRING}),
                    ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = 0, .type = TA_BOOLEAN})};
                root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_SHAPE_READ,
                    .type = TA_DYNAMIC, .arguments = {operands, 3}});
            } else if (scenario == GLOBAL) {
                root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GLOBAL_OBJECT,
                    .type = TA_RECORD});
                pair->function.result_type = TA_RECORD;
            } else if (scenario == EVAL || scenario == PROXY) {
                root = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_READ_INTRINSIC_BINDING,
                    .type = TA_DYNAMIC, .arguments = {(uint32_t[]){ta_ir_i32_const(ir, (ta_ir_i32_const_fields){
                        .i32 = scenario == EVAL ? TA_NATIVE_GLOBAL_FUNCTION : TA_NATIVE_GLOBAL_PROXY, .type = TA_BOOLEAN})}, 1}});
            } else root = ta_test_local(ir, 0, TA_DYNAMIC);
            ir->result = pair->function.result_type;
            emitted = emitted && ta_ir_prepare(ir, &root, false);
            ta_continuation_piece piece = {0};
            if (leaf)
                emitted = emitted && ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                    ta_ir_select_continuation(ir, body, &piece);
            else emitted = emitted && ta_ir_emit_code(ir, body, root);
            emitted = emitted && (ta_wasm_link(program) == TA_WASM_LINKED);
            bool closed = scenario == DATA || scenario == CALL || scenario == BIND || scenario == SHAPE_CALL;
            bool checked = emitted && program->closed_coercions == closed &&
                (!closed || program->closed_native_calls == (scenario == DATA));
            if (!checked) fprintf(stderr, "ir-test: closed coercion scenario %u leaf %u failed\n", scenario, leaf);
            passed &= checked;
            ta_ir_end(ir);
        }
    return passed;
}

/* Selection retains a symbolic call edge and a leave at the transfer itself.
 * Neither a pending operation, an arbitrary emitted piece, nor a continuation
 * leaf may acquire that transfer merely because it ends a selected byte span. */
static bool ta_test_tail_selection(ta_test_pair *pair)
{
    bool passed = true;
    for (uint32_t scenario = 0; scenario < 6; ++scenario) {
        ta_test_begin(pair);
        ta_ir *ir = &pair->ir;
        ta_body *body = &pair->tree.body;
        ta_program *program = body->program;
        pair->function = (ta_function){.result_type = scenario == 5 ? TA_VOID : TA_NUMBER};
        body->function = &pair->function;
        program->functions = &pair->function;
        program->function_count = 1;
        program->target = TA_TINYSCRIPT_TARGET_WASM;
        ir->program = program;
        ir->function = scenario == 3 ? NULL : &pair->function;
        ir->result = pair->function.result_type;
        uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = 0, .type = ir->result});
        uint32_t root = scenario == 1 ? ta_ir_unary(ir, (ta_ir_unary_fields){
            .opcode = TA_IR_OP_F64_NEG, .type = TA_NUMBER, .operand = call}) : call;
        if (scenario < 2 || scenario == 4)
            root = ta_ir_return(ir, (ta_ir_return_fields){.value = root});
        if (scenario == 5) {
            uint32_t steps[] = {call, ta_ir_return(ir, (ta_ir_return_fields){0})};
            root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {steps, 2}});
        }
        passed &= ta_ir_prepare(ir, &root, false);
        if (scenario == 4) {
            ta_continuation_piece piece = {0};
            passed &= ta_ir_continuations(ir, root, &(ta_ir_continuation_outputs){.plan = &piece.plan}) &&
                ta_ir_select_continuation(ir, body, &piece);
        } else passed &= ta_ir_emit(ir, body, root);
        const ta_call_site *fixup = program->calls;
        bool tail = scenario == 0 || scenario == 2 || scenario == 5;
        passed &= fixup != NULL;
        if (fixup != NULL) {
            passed &= fixup->function == 0 && fixup->operand[-1] == (tail ? TA_OP_RETURN_CALL : TA_OP_CALL);
            if (scenario != 4) {
                bool leaves = false;
                for (const ta_root_site *site = body->roots->sites; site != NULL; site = site->previous)
                    leaves |= site->kind == TA_ROOT_LEAVE && site->at == fixup->operand - 1;
                passed &= leaves == tail && body->roots->calls != NULL &&
                    body->roots->calls->resolved == &fixup->resolved;
            }
        }
        ta_ir_end(ir);
    }
    if (!passed) fprintf(stderr, "ir-test: verified tail selection or root transfer failed\n");
    return passed;
}

/* Stores and comparisons in the executable delivery fixture use raw i64 bits, so NaNs, tagged
 * values and signed zero are checked without converting them through the embedding API. */
static void ta_test_delivery_word(ta_writer *writer, uint32_t address, uint64_t bits)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)address);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, bits);
    ta_write_byte(writer, TA_OP_I64_STORE);
    ta_write_unsigned(writer, 3);
    ta_write_unsigned(writer, 0);
}

/* Validate the actual emitted delivery block in small ordinary WASM functions. The optional test
 * mode gives those same modules to resume-delivery.mjs to execute in V8 without a runtime build. */
static bool ta_test_delivery_fixtures(ta_test_pair *pair, ta_bytes delivery)
{
    enum { WORKSPACE = 512 * 1024, DESTINATION = 8 * (TA_SUSPEND_HEADER + 3) };
    static const uint8_t module_header[] = {
        0, 0x61, 0x73, 0x6d, 1, 0, 0, 0,
        1, 5, 1, 0x60, 0, 1, TA_NUMBER, /* () -> f64 */
        3, 2, 1, 0, /* One function of that type. */
        5, 3, 1, 0, 1, /* One page of memory. */
        7, 8, 1, 4, 'm', 'a', 'i', 'n', 0, 0
    };
    static const struct {
        uint8_t flag, completion;
        bool absent;
        uint64_t input, expected;
    } cases[] = {
        {0, TA_SUSPEND_NORMAL, false, UINT64_C(0xfff9000100000042), UINT64_C(0xfff9000100000042)},
        {0, TA_SUSPEND_NORMAL, false, UINT64_C(0x8000000000000000), UINT64_C(0x8000000000000000)},
        {0, TA_SUSPEND_NORMAL, false, UINT64_C(0x7ff8123456789abc), UINT64_C(0x7ff8123456789abc)},
        {0, TA_SUSPEND_NORMAL, false, UINT64_C(0x3f800000), UINT64_C(0x3f800000)},
        {0, TA_SUSPEND_NORMAL, false, UINT64_C(0x80000001), UINT64_C(0x80000001)}, /* generator start */
        {1, TA_SUSPEND_NORMAL, false, UINT64_C(0xbff0000000000000), UINT64_MAX}, /* -1 */
        {1, TA_SUSPEND_NORMAL, false, UINT64_C(0x41e0000000000000), UINT64_C(0x80000000)},
        {1, TA_SUSPEND_NORMAL, false, UINT64_C(0x41efffffffe00000), UINT64_C(0xffffffff)},
        {0, TA_SUSPEND_THROWN, false, UINT64_C(0xfff9000100000042), 42},
        {1, TA_SUSPEND_THROWN, false, UINT64_C(0x7ff8000000000000), 42}, /* must not truncate */
        {0, TA_SUSPEND_NORMAL, true, UINT64_C(0xfff9000100000042), 42},
        {0, TA_SUSPEND_THROWN, true, UINT64_C(0xfff9000100000042), 42}
    };
    uint8_t *memory = calloc(2, WORKSPACE);
    if (memory == NULL) return false;
    bool passed = true;
    for (uint32_t moved = 0; passed && moved < 2; ++moved)
        for (size_t index = 0; passed && index < sizeof cases / sizeof *cases; ++index) {
            uint32_t frame = moved ? 2048u : 256u;
            ta_buffer body = {pair->hand.scratch, sizeof pair->hand.scratch, 0};
            ta_writer writer = {&body, false};
            ta_write_unsigned(&writer, 1); /* Three i32 locals: unused, frame, descriptor. */
            ta_write_unsigned(&writer, 3);
            ta_write_byte(&writer, TA_BOOLEAN);
            ta_write_byte(&writer, TA_OP_I32_CONST);
            ta_write_signed(&writer, (int32_t)frame);
            ta_index_instruction(&writer, TA_OP_LOCAL_SET, 1);
            ta_test_delivery_word(&writer, frame + 8 * TA_SUSPEND_RESULT,
                cases[index].absent ? 0 : DESTINATION | cases[index].flag);
            ta_test_delivery_word(&writer, frame + 8 * TA_SUSPEND_COMPLETION, cases[index].completion);
            ta_test_delivery_word(&writer, frame + 8 * TA_SUSPEND_INPUT, cases[index].input);
            for (uint32_t adjacent = 0; adjacent < 3; ++adjacent)
                ta_test_delivery_word(&writer, frame + DESTINATION - 8 + 8 * adjacent, 42);
            ta_write(&writer, delivery);
            for (uint32_t adjacent = 0; adjacent < 3; ++adjacent) {
                ta_write_byte(&writer, TA_OP_I32_CONST);
                ta_write_signed(&writer, (int32_t)(frame + DESTINATION - 8 + 8 * adjacent));
                ta_write_byte(&writer, TA_OP_I64_LOAD);
                ta_write_unsigned(&writer, 3);
                ta_write_unsigned(&writer, 0);
                ta_write_byte(&writer, TA_OP_I64_CONST);
                ta_write_signed64(&writer, adjacent == 1 ? cases[index].expected : 42);
                ta_write_byte(&writer, TA_OP_I64_EQ);
                if (adjacent != 0) ta_write_byte(&writer, TA_OP_I32_AND);
            }
            ta_write_byte(&writer, TA_OP_F64_CONVERT_I32_U);
            ta_write_byte(&writer, TA_OP_END);
            ta_buffer image = {pair->tree.code_bytes, sizeof pair->tree.code_bytes, 0};
            ta_writer module = {&image, false};
            ta_write(&module, (ta_bytes){module_header, sizeof module_header});
            ta_write_byte(&module, 10);
            uint32_t length = (uint32_t)body.length;
            ta_write_unsigned(&module, length + (length < 128 ? 2u : 3u));
            ta_write_unsigned(&module, 1);
            ta_write_unsigned(&module, length);
            ta_write(&module, (ta_bytes){body.data, body.length});
            ta_tinyscript_program *program = NULL;
            ta_tinyscript_diagnostic diagnostic = {0};
            ta_tinyscript_status status = ta_tinyscript_program_open(&(ta_tinyscript_program_request){
                .image = {image.data, image.length}, .inspection = UINT32_MAX,
                .workspace = {memory, 2 * WORKSPACE, 0}}, &program, &diagnostic);
            passed = !writer.failed && !module.failed && status == TA_TINYSCRIPT_OK;
            if (!passed) fprintf(stderr, "ir-test: resume delivery vector %zu, moved %u, status %u: %s\n",
                index, moved, status, diagnostic.message ? diagnostic.message : "invalid module");
            if (passed && pair->delivery_fixtures) {
                uint8_t size[] = {(uint8_t)image.length, (uint8_t)(image.length >> 8),
                    (uint8_t)(image.length >> 16), (uint8_t)(image.length >> 24)};
                passed = fwrite(size, 1, sizeof size, stdout) == sizeof size &&
                    fwrite(image.data, 1, image.length, stdout) == image.length;
            }
        }
    free(memory);
    return passed;
}

/* The resume prologue has exactly one fixed delivery block, for one or four operations and across
 * body-piece boundaries. Each leaving operation writes its own descriptor, including void ones;
 * suspension intrinsics must not inherit numeric conversion. Await uses GENERATOR_YIELD too. */
static bool ta_test_suspend_destinations(ta_test_pair *pair)
{
    static const uint8_t delivery[] = {
        TA_OP_LOCAL_GET, 1, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_RESULT, TA_OP_LOCAL_TEE, 2,
        TA_OP_I32_EQZ, TA_OP_I32_EQZ,
        TA_OP_LOCAL_GET, 1, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_COMPLETION,
        TA_OP_I32_CONST, TA_SUSPEND_THROWN, TA_OP_I32_NE, TA_OP_I32_AND, TA_OP_IF, TA_VOID,
        TA_OP_LOCAL_GET, 1, TA_OP_LOCAL_GET, 2, TA_OP_I32_CONST, 0x7e, TA_OP_I32_AND, TA_OP_I32_ADD,
        TA_OP_LOCAL_GET, 2, TA_OP_I32_CONST, 1, TA_OP_I32_AND, TA_OP_IF, TA_I64,
        TA_OP_LOCAL_GET, 1, TA_OP_I64_LOAD, 3, 8 * TA_SUSPEND_INPUT,
        TA_OP_F64_REINTERPRET_I64, TA_OP_I64_TRUNC_F64_S, TA_OP_ELSE,
        TA_OP_LOCAL_GET, 1, TA_OP_I64_LOAD, 3, 8 * TA_SUSPEND_INPUT, TA_OP_END,
        TA_OP_I64_STORE, 3, 0, TA_OP_END,
        TA_OP_LOCAL_GET, 1, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_POSITION, TA_OP_LOCAL_SET, 2, TA_OP_ELSE
    };
    static const struct { uint32_t intrinsic; uint8_t result; bool suspend; } cases[] = {
        {0, TA_NUMBER, false}, {0, TA_BOOLEAN, false}, {0, TA_I64, false}, {0, TA_F32, false},
        {0, TA_VOID, false}, {TA_INTRINSIC_VALUE_TO_NUMBER, TA_NUMBER, false},
        {TA_INTRINSIC_VALUE_READ_FIELD, TA_DYNAMIC, false},
        {TA_INTRINSIC_GENERATOR_YIELD, TA_DYNAMIC, true}, {TA_INTRINSIC_GENERATOR_DELEGATE, TA_DYNAMIC, true},
        {TA_INTRINSIC_GENERATOR_START, TA_BOOLEAN, true}, {TA_INTRINSIC_ASYNC_START, TA_BOOLEAN, true},
        {TA_INTRINSIC_GENERATOR_YIELD, TA_VOID, true}
    };
    static const uint8_t code[] = {TA_OP_CALL, 0}, arguments[] = {TA_DYNAMIC};
    static const uint8_t waiting[] = {
        TA_OP_LOCAL_GET, 1, TA_OP_I64_CONST, TA_SUSPEND_WAITING,
        TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_COMPLETION
    };
    static const uint8_t synchronous[] = {
        TA_OP_LOCAL_GET, 1, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_RESULT, TA_OP_LOCAL_TEE, 2,
        TA_OP_IF, TA_VOID, TA_OP_LOCAL_GET, 1, TA_OP_LOCAL_GET, 2, TA_OP_I32_CONST, 0x7e,
        TA_OP_I32_AND, TA_OP_I32_ADD, TA_OP_LOCAL_GET, 5, TA_OP_I64_STORE, 3, 0, TA_OP_END,
        TA_OP_LOCAL_GET, 1, TA_OP_I32_LOAD, 2, 8 * TA_SUSPEND_POSITION, TA_OP_LOCAL_SET, 2,
        TA_OP_BR, 2
    };
    bool passed = TA_SUSPEND_HEADER == 14 && TA_SUSPEND_RESULT == 13;
    ta_bytes executable = {0};
    for (uint32_t sites = 1; sites <= 4; sites += 3)
        for (size_t scenario = 0; scenario < sizeof cases / sizeof *cases; ++scenario) {
            ta_test_begin(pair);
            pair->function = (ta_function){.parameter_count = 1, .parameter_types = {TA_DYNAMIC},
                .result_type = TA_VOID, .code = {code, sizeof code}, .suspending_path = true};
            ta_continuation_step steps[4] = {0};
            ta_continuation_selection selections[4] = {0};
            for (uint32_t index = 0; index < sites; ++index) {
                steps[index] = (ta_continuation_step){.kind = cases[scenario].intrinsic ? TA_IR_CALL_INTRINSIC : TA_IR_CALL_DEFINITION,
                    .index = cases[scenario].intrinsic, .height = 3 + index, .pops = 1, .arguments = arguments,
                    .result = cases[scenario].result, .leader = true, .suspend = cases[scenario].suspend,
                    .handler = UINT32_MAX};
                selections[index] = (ta_continuation_selection){.code = {code, sizeof code}};
            }
            ta_continuation_step last = {.kind = TA_IR_RETURN, .result = TA_VOID, .leader = true, .handler = UINT32_MAX};
            ta_continuation_selection selected = {0};
            ta_continuation_piece first = {.plan = {.count = sites, .maximum = 2 + sites, .steps = steps}, .selected = selections};
            ta_continuation_piece empty = {.previous = &first};
            ta_continuation_piece final = {.previous = &empty, .plan = {.count = 1, .steps = &last}, .selected = &selected};
            ta_frame_live live = {.code = pair->function.code, .pieces = &final};
            ta_image image = {.functions = &pair->function, .count = 1, .frame_liveness = &live};
            ta_shadow_module module = {.image = &image, .globals_global = 1};
            ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena},
                .resume_global = 2};
            bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten;
            size_t deliveries = 0;
            for (size_t at = 0; at + sizeof delivery <= pair->hand.code.length; ++at)
                if (memcmp(pair->hand.code.data + at, delivery, sizeof delivery) == 0) {
                    ++deliveries;
                    executable = (ta_bytes){pair->hand.code.data + at, sizeof delivery - 8};
                }
            checked &= deliveries == 1;
            ta_bytes emitted = {pair->hand.code.data, pair->hand.code.length};
            /* One call-out per body, never one per site. Its synchronous result bypasses
             * resume delivery (including numeric i32 conversion) and uses the exact descriptor.
             * Suspension-only bodies need neither this block nor its extra dispatch label. */
            checked &= ta_test_occurrences(emitted, (ta_bytes){waiting, sizeof waiting}) ==
                (cases[scenario].suspend ? 0u : 1u);
            checked &= ta_test_occurrences(emitted, (ta_bytes){synchronous, sizeof synchronous}) ==
                (cases[scenario].suspend ? 0u : 1u);
            for (uint32_t index = 0; index < sites; ++index) {
                pair->tree.code.length = 0;
                ta_writer *expected = &pair->tree.body.writer;
                ta_index_instruction(expected, TA_OP_LOCAL_GET, 1);
                ta_write_byte(expected, TA_OP_I64_CONST);
                uint32_t descriptor = cases[scenario].result == TA_VOID ? 0 : 8 * (TA_SUSPEND_HEADER + 3 + index);
                if (!cases[scenario].suspend && cases[scenario].result == TA_BOOLEAN) descriptor |= 1;
                ta_write_signed64(expected, descriptor);
                ta_write_byte(expected, TA_OP_I64_STORE);
                ta_write_unsigned(expected, 3);
                ta_write_unsigned(expected, 8 * TA_SUSPEND_RESULT);
                size_t destinations = 0;
                for (size_t at = 0; at + pair->tree.code.length <= pair->hand.code.length; ++at)
                    if (memcmp(pair->hand.code.data + at, pair->tree.code.data, pair->tree.code.length) == 0) ++destinations;
                checked &= destinations == (cases[scenario].result == TA_VOID ? sites : 1u) && !expected->failed;
            }
            if (!checked) fprintf(stderr, "ir-test: resume destination scenario %zu, sites %u, blocks %zu\n",
                scenario, sites, deliveries);
            passed &= checked;
            ta_ir_end(&pair->ir);
        }
    if (passed) passed &= ta_test_delivery_fixtures(pair, executable);
    return passed;
}

/* Only addition widens the numeric guard, and only to exact primitive tags.
 * This also catches a lost optimization that semantic tests alone cannot see. */
static bool ta_test_addition_guard(ta_test_pair *pair)
{
    static const uint16_t intrinsics[] = {TA_INTRINSIC_VALUE_ADD, TA_INTRINSIC_VALUE_TO_NUMBER,
        TA_INTRINSIC_VALUE_NUMERIC_PLUS, TA_INTRINSIC_VALUE_ARITHMETIC};
    static const uint8_t code[] = {TA_OP_CALL, 0};
    static const uint8_t kinds[] = {TA_STRING, TA_BIGINT, TA_BOOLEAN, TA_NULL, TA_VOID, TA_SYMBOL,
        TA_RECORD, TA_ARRAY, TA_FUNCTION, TA_NATIVE, TA_PROXY, TA_ACCESSOR, 0};
    bool passed = true;
    for (size_t scenario = 0; scenario < sizeof intrinsics / sizeof *intrinsics; ++scenario) {
        ta_test_begin(pair);
        uint8_t signature = ta_intrinsics[intrinsics[scenario]].type;
        uint32_t count = ta_signatures[signature].count;
        uint8_t result = ta_signatures[signature].result;
        pair->function = (ta_function){.result_type = result, .code = {code, sizeof code},
            .suspending_path = true};
        ta_continuation_step step = {.kind = TA_IR_CALL_INTRINSIC, .index = intrinsics[scenario],
            .height = count, .pops = count, .arguments = ta_signatures[signature].arguments, .result = result,
            .leader = true, .handler = UINT32_MAX};
        ta_continuation_selection selection = {.code = {code, sizeof code}};
        ta_continuation_piece piece = {.plan = {.count = 1, .maximum = count, .steps = &step}, .selected = &selection};
        ta_frame_live live = {.code = pair->function.code, .pieces = &piece};
        uint16_t intrinsic = intrinsics[scenario];
        ta_image image = {.functions = &pair->function, .count = 1, .frame_liveness = &live,
            .imports = &intrinsic, .import_count = 1};
        ta_shadow_module module = {.image = &image, .globals_global = 1};
        ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
        bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten;
        for (size_t kind = 0; kind < sizeof kinds / sizeof *kinds; ++kind) {
            pair->tree.code.length = 0;
            ta_writer *expected = &pair->tree.body.writer;
            ta_index_instruction(expected, TA_OP_LOCAL_GET, 4); /* No locals: the saved engine temporary. */
            ta_write_byte(expected, TA_OP_I64_CONST);
            ta_write_signed64(expected, ta_tag_prefix(kinds[kind]) >> 32);
            ta_write_byte(expected, TA_OP_I64_EQ);
            checked &= ta_test_occurrences((ta_bytes){pair->hand.code.data, pair->hand.code.length},
                (ta_bytes){pair->tree.code.data, pair->tree.code.length}) == (scenario == 0 && kind < 6 ? 2u : 0u);
        }
        if (!checked) fprintf(stderr, "ir-test: addition primitive guard scenario %zu failed\n", scenario);
        passed &= checked;
    }
    return passed;
}

/* Handler state is a plan fact, independent of selected instruction bytes. No-catch bodies need
 * no site writes, including at leaders. Mixed bodies cache only along fallthrough: resume entry
 * invalidates both facts, absent handlers need no base, and dispatch must not store either twice. */
static bool ta_test_suspend_handlers(ta_test_pair *pair)
{
    enum { ABSENT, ABSENT_LEADERS, SAME, BASE, LEAVE, REENTER, LEADERS, RESUME, SUSPEND, DISPATCH, THROW, SCENARIOS };
    static const struct { uint32_t handler, base; } writes[] = {
        {0, 0}, {0, 0}, {1, 1}, {1, 2}, {2, 1}, {3, 1}, {4, 4}, {2, 2}, {2, 1}, {4, 4}, {2, 1}
    };
    static const uint8_t code[] = {TA_OP_I32_CONST, 0, TA_OP_DROP}, argument[] = {TA_DYNAMIC}, thrown[] = {TA_OP_THROW, 0};
    static const uint8_t handler_set[] = {TA_OP_LOCAL_SET, 2}, base_set[] = {TA_OP_LOCAL_SET, 3};
    static const uint8_t handler_store[] = {TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_HANDLER};
    static const uint8_t base_store[] = {TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_HANDLER_BASE};
    static const uint8_t argument_range[] = {TA_OP_LOCAL_GET, 0, TA_OP_I64_CONST, TA_SUSPEND_HEADER + 2,
        TA_OP_I64_STORE, 3, 8 * TA_SUSPEND_ARGUMENTS};
    bool passed = true;
    for (uint32_t scenario = 0; scenario < SCENARIOS; ++scenario) {
        ta_test_begin(pair);
        pair->function = (ta_function){.result_type = TA_VOID, .code = {code, sizeof code}, .suspending_path = true};
        ta_continuation_step steps[5] = {0};
        ta_continuation_selection selected[5] = {0};
        for (uint32_t index = 0; index < 4; ++index) {
            steps[index] = (ta_continuation_step){.kind = TA_IR_CALL_INTRINSIC, .index = TA_INTRINSIC_VALUE_TRUTH,
                .result = TA_VOID, .leader = index == 0 || scenario == LEADERS || scenario == DISPATCH ||
                    scenario == ABSENT_LEADERS, .handler = scenario <= ABSENT_LEADERS ? UINT32_MAX : 4};
            selected[index] = (ta_continuation_selection){.code = {code, sizeof code}, .nonreentrant = true};
            if (scenario == BASE && index >= 2) steps[index].handler_base = 1;
            if ((scenario == LEAVE && index >= 2) || (scenario == REENTER && index == 1) ||
                (scenario == SUSPEND && index >= 2) || (scenario == THROW && index >= 1))
                steps[index].handler = UINT32_MAX;
            if (scenario == DISPATCH) {
                steps[index].kind = TA_IR_CALL_DEFINITION;
                selected[index].nonreentrant = false;
            }
        }
        if (scenario == RESUME) {
            steps[2].index = TA_INTRINSIC_RESUME_KIND;
            steps[2].leader = true;
            steps[2].result = TA_BOOLEAN;
        }
        if (scenario == SUSPEND || scenario == THROW) {
            steps[1].pops = steps[1].height = 1;
            steps[1].arguments = argument;
            if (scenario == SUSPEND) {
                steps[1].index = TA_INTRINSIC_GENERATOR_YIELD;
                steps[1].suspend = true;
                steps[2].leader = true;
            } else {
                steps[1].kind = TA_IR_THROW;
                selected[1].code = (ta_bytes){thrown, sizeof thrown};
            }
        }
        steps[4] = (ta_continuation_step){.kind = TA_IR_RETURN, .result = TA_VOID, .leader = true, .handler = UINT32_MAX};
        ta_continuation_piece piece = {.plan = {.steps = steps, .count = 5, .maximum = 2}, .selected = selected};
        ta_frame_live live = {.code = pair->function.code, .pieces = &piece};
        ta_image image = {.functions = &pair->function, .count = 1, .frame_liveness = &live};
        ta_shadow_module module = {.image = &image, .globals_global = 1};
        ta_suspend_output output = {.output = {.output = &pair->hand.body.writer, .arena = &pair->hand.arena}};
        bool checked = ta_suspend_rewrite(&module, &pair->function, &output) && output.output.rewritten;
        ta_bytes emitted = {pair->hand.code.data, pair->hand.code.length};
        checked &= ta_test_occurrences(emitted, (ta_bytes){handler_set, sizeof handler_set}) == writes[scenario].handler + 1 &&
            ta_test_occurrences(emitted, (ta_bytes){base_set, sizeof base_set}) == writes[scenario].base + 1 &&
            ta_test_occurrences(emitted, (ta_bytes){handler_store, sizeof handler_store}) == writes[scenario].handler + 1 &&
            ta_test_occurrences(emitted, (ta_bytes){base_store, sizeof base_store}) == writes[scenario].base &&
            ta_test_occurrences(emitted, (ta_bytes){argument_range, sizeof argument_range}) == 1;
        if (!checked) fprintf(stderr, "ir-test: saved handler scenario %u failed\n", scenario);
        passed &= checked;
        ta_ir_end(&pair->ir);
    }
    return passed;
}

/* Length-prefixed actual modules for the independent engine test. Bit 31 of
 * count distinguishes a merged module (which exports its own memory and tag). */
static bool ta_test_dispatch_fixture(const ta_buffer *output, uint32_t count, uint32_t imports)
{
    uint32_t fields[] = {count, imports, (uint32_t)output->length};
    for (size_t field = 0; field < 3; ++field) {
        uint32_t value = fields[field];
        uint8_t encoded[] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
        if (fwrite(encoded, 1, sizeof encoded, stdout) != sizeof encoded) return false;
    }
    return fwrite(output->data, 1, output->length, stdout) == output->length;
}

/* Exercise the real adapter, not a dispatch lookalike. Small vectors cover empty
 * images, partial pages and page boundaries; the optional engine fixture reaches
 * the physical function-index limit without making the fast pass exhaustive. */
static bool ta_test_resume_dispatch(ta_test_pair *pair)
{
    static const struct { uint32_t count, imports; } cases[] = {
        {0, 0}, {1, 0}, {129, 0}, {259, 0}, {129, 1}, {260, 0}, {16300, 0}
    };
    static const uint8_t identity[] = {TA_OP_LOCAL_GET, 0, TA_OP_END};
    static const uint8_t thrown[] = {TA_OP_LOCAL_GET, 0, TA_OP_THROW, 0, TA_OP_END};
    static const uint8_t nothing[] = {TA_OP_END};
    static const uint8_t lanes[] = {TA_I64, TA_NUMBER, TA_BOOLEAN, TA_F32, TA_VOID, TA_I64};
    static const uint8_t constant[] = {TA_OP_F64_CONST, 0,0,0,0,0,0,0x45,0x40, TA_OP_END}; /* 42 */
    static const uint8_t dispatch[] = {TA_OP_LOCAL_GET, 3, TA_OP_I32_CONST, 7, TA_OP_I32_SHR_U, TA_OP_BR_TABLE};
    /* A minimal runtime lets merge relocate the actual adapter's branch tables
     * without building any WASM runtime. */
    static const uint8_t runtime[] = {0,97,115,109,1,0,0,0,
        1,5,1,96,1,126,0, 5,3,1,0,1, 13,3,1,0,0,
        7,22,2,6,'m','e','m','o','r','y',2,0,
        9,'e','x','c','e','p','t','i','o','n',4,0};
    uint16_t import = TA_INTRINSIC_CALL_UNARY;
    bool passed = true;
    for (size_t scenario = 0; passed && scenario < (pair->dispatch_large ? 7u : 6u); ++scenario) {
        uint32_t count = cases[scenario].count;
        size_t capacity = 4u * 1024u * 1024u, workspace = count > 1000 ? 128u * 1024u * 1024u : 16u * 1024u * 1024u;
        uint8_t *bytes = malloc(3 * capacity), *scratch = malloc(workspace);
        ta_function *functions = calloc(count + 1u, sizeof *functions);
        ta_root_body *roots = calloc(count + 1u, sizeof *roots);
        if (bytes == NULL || scratch == NULL || functions == NULL || roots == NULL) {
            free(bytes); free(scratch); free(functions); free(roots);
            return false;
        }
        for (uint32_t index = 0; index < count; ++index) {
            uint8_t lane = lanes[index % 6];
            functions[index] = (ta_function){.parameter_count = lane != TA_VOID,
                .result_type = lane, .parameter_types = {lane},
                .code = index % 6 == 5 ? (ta_bytes){thrown, sizeof thrown} : lane == TA_VOID ?
                    (ta_bytes){nothing, sizeof nothing} : (ta_bytes){identity, sizeof identity}};
            /* A full-width guest needs a private typed helper with one more
             * parameter for its selector. Keep normal loading and inspection
             * honest at the boundary, not only for the small scalar fixtures. */
            if (scenario == 1) {
                functions[index].parameter_count = TA_MAX_PARAMETERS;
                for (uint32_t parameter = 0; parameter < TA_MAX_PARAMETERS; ++parameter)
                    functions[index].parameter_types[parameter] = TA_I64;
            }
            roots[index] = (ta_root_body){.owner = index, .code = functions[index].code,
                .previous = index == 0 ? NULL : &roots[index - 1]};
        }
        ta_continuation_step step = {.kind = TA_IR_F64_CONST, .result = TA_NUMBER,
            .leader = true, .handler = UINT32_MAX};
        ta_continuation_selection selection = {.code = {constant, sizeof constant - 1}};
        ta_continuation_piece piece = {.plan = {.steps = &step, .count = 1, .maximum = 1}, .selected = &selection};
        ta_frame_live live = {.code = {constant, sizeof constant}, .pieces = &piece};
        if (scenario == 5) {
            functions[128] = (ta_function){.async = true, .result_type = TA_NUMBER, .code = live.code};
            roots[128].code = live.code;
        }
        ta_image image = {.functions = functions, .count = count, .imports = &import,
            .import_count = cases[scenario].imports, .target = TA_TINYSCRIPT_TARGET_WASM,
            .root_bodies = count == 0 ? NULL : &roots[count - 1], .frame_liveness = scenario == 5 ? &live : NULL};
        ta_buffer output = {bytes, capacity, 0};
        ta_arena arena = {scratch, workspace, 0, NULL};
        passed = ta_emit(&image, &output, &arena) == TA_EMITTED;
        /* One page dispatch serves both modes; conversions live in shared
         * signature wrappers rather than a target-sized linear chain. */
        passed &= ta_test_occurrences((ta_bytes){output.data, output.length},
            (ta_bytes){dispatch, sizeof dispatch}) == (count == 0 ? 0u : 1u);
        ta_tinyscript_runtime_image_request listing = {.module = {bytes, output.length},
            .scratch = {scratch, workspace, 0}, .listing = 1};
        ta_buffer listed = {bytes + capacity, capacity, 0};
        ta_tinyscript_diagnostic diagnostic = {0};
        for (uint32_t converted_listing = 0; converted_listing < 2; ++converted_listing) {
            listing.listing = converted_listing;
            passed &= ta_tinyscript_runtime_image(&listing, &listed) == TA_TINYSCRIPT_OK;
            /* A converted listing has no engine marker: both ordinary reopen
             * and explicit inspection must accept its full-width helpers. */
            for (uint32_t inspection = 0; inspection < 2; ++inspection) {
                ta_tinyscript_program *program = NULL;
                ta_tinyscript_program_request prepare = {.image = {listed.data, listed.length},
                    .workspace = {scratch, workspace, 0}, .inspection = inspection};
                passed &= ta_tinyscript_program_open(&prepare, &program, &diagnostic) == TA_TINYSCRIPT_OK;
                if (program != NULL) ta_tinyscript_program_close(program);
            }
        }
        if (pair->dispatch_fixtures && passed)
            passed &= ta_test_dispatch_fixture(&output, count, cases[scenario].imports);
        if (cases[scenario].imports == 0) {
            ta_tinyscript_merge_request merge = {.runtime = {runtime, sizeof runtime},
                .module = {output.data, output.length}, .scratch = {scratch, workspace, 0}};
            ta_buffer merged = {bytes + 2 * capacity, capacity, 0};
            passed &= ta_tinyscript_merge(&merge, &merged) == TA_TINYSCRIPT_OK;
            if (pair->dispatch_fixtures && passed)
                passed &= ta_test_dispatch_fixture(&merged, count | UINT32_C(0x80000000), 0);
            merge.scratch.capacity = 16;
            passed &= ta_tinyscript_merge(&merge, &merged) == TA_TINYSCRIPT_LIMIT && merged.length == 0;
        }
        listing.scratch.capacity = 1;
        passed &= ta_tinyscript_runtime_image(&listing, &listed) == TA_TINYSCRIPT_LIMIT && listed.length == 0;
        arena = (ta_arena){scratch, 128, 0, NULL};
        output.length = 0;
        passed &= ta_emit(&image, &output, &arena) == TA_EMIT_WORKSPACE_EXHAUSTED;
        arena = (ta_arena){scratch, workspace, 0, NULL};
        output.capacity = 16;
        output.length = 0;
        passed &= ta_emit(&image, &output, &arena) == TA_EMIT_IMAGE_FULL;
        if (!passed) fprintf(stderr, "ir-test: indexed resume dispatch count %u: %s\n", count,
            diagnostic.message ? diagnostic.message : "emission, inspection, merge or limit check failed");
        free(bytes); free(scratch); free(functions); free(roots);
    }
    return passed;
}

int main(int argc, char **argv)
{
    ta_test_pair *pair = calloc(1, sizeof *pair);
    if (pair == NULL) return 1;
    if (argc == 2 && strcmp(argv[1], "--capture-loads") == 0) {
        bool passed = ta_test_capture_loads(pair);
        free(pair);
        return passed ? 0 : 1;
    }
    if (argc == 2 && strcmp(argv[1], "--resume-delivery") == 0) {
        pair->delivery_fixtures = true;
        bool fixtures = ta_test_suspend_destinations(pair);
        free(pair);
        return fixtures ? 0 : 1;
    }
    if (argc == 2 && (strcmp(argv[1], "--resume-dispatch") == 0 || strcmp(argv[1], "--resume-dispatch-large") == 0)) {
        pair->dispatch_fixtures = true;
        pair->dispatch_large = strcmp(argv[1], "--resume-dispatch-large") == 0;
        bool fixtures = ta_test_resume_dispatch(pair);
        free(pair);
        return fixtures ? 0 : 1;
    }
    bool passed = ta_test_box(pair);
    passed &= ta_test_calls_and_throws(pair);
    passed &= ta_test_control(pair);
    passed &= ta_test_printer(pair);
    passed &= ta_test_representation(pair);
    passed &= ta_test_depth(pair);
    passed &= ta_test_typeof_sharing(pair);
    passed &= ta_test_optimize(pair);
    passed &= ta_test_capture_loads(pair);
    passed &= ta_test_cfg_stores(pair);
    passed &= ta_test_cfg_transfers(pair);
    passed &= ta_test_frame_live(pair);
    passed &= ta_test_frame_intervals(pair);
    passed &= ta_test_continuation_operands(pair);
    passed &= ta_test_continuation_conditional(pair);
    passed &= ta_test_continuation_loops(pair);
    passed &= ta_test_continuation_exception(pair);
    passed &= ta_test_continuation_arena(pair);
    passed &= ta_test_continuation_fallback(pair);
    passed &= ta_test_verification(pair);
    passed &= ta_test_dispatch_selection(pair);
    passed &= ta_test_signatures(pair);
    passed &= ta_test_pipeline(pair);
    passed &= ta_test_source_ordinals(pair);
    passed &= ta_test_emission_transaction(pair);
    passed &= ta_test_code_needs(pair);
    passed &= ta_test_dispatch_needs(pair);
    passed &= ta_test_ordinary_roots(pair);
    passed &= ta_test_resume_bulk_copy(pair);
    passed &= ta_test_root_fresh_writes(pair);
    passed &= ta_test_root_owners(pair);
    passed &= ta_test_root_globals_and_landings(pair);
    passed &= ta_test_suspend_entries(pair);
    passed &= ta_test_suspend_arguments(pair);
    passed &= ta_test_suspend_stack(pair);
    passed &= ta_test_suspend_locals(pair);
    passed &= ta_test_suspend_shared_slots(pair);
    passed &= ta_test_shared_undefined(pair);
    passed &= ta_test_shared_undefined_padding(pair);
    passed &= ta_test_reentry_selection(pair);
    passed &= ta_test_data_read_selection(pair);
    passed &= ta_test_primitive_results(pair);
    passed &= ta_test_guest_selection(pair);
    passed &= ta_test_callable_preparation(pair);
    passed &= ta_test_guest_identities(pair);
    passed &= ta_test_wasm_link_outcomes(pair);
    passed &= ta_test_guest_recursion(pair);
    passed &= ta_test_scheduler_tail_bridges(pair);
    passed &= ta_test_callback_selection(pair);
    passed &= ta_test_callback_boxing(pair);
    passed &= ta_test_callback_recursion(pair);
    passed &= ta_test_closed_coercions(pair);
    passed &= ta_test_tail_selection(pair);
    passed &= ta_test_suspend_destinations(pair);
    passed &= ta_test_addition_guard(pair);
    passed &= ta_test_suspend_handlers(pair);
    passed &= ta_test_resume_dispatch(pair);
    free(pair);
    if (!passed) return 1;
    printf("ir-test: the IR writes what the code helpers write\n");
    return 0;
}
