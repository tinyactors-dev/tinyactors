/* The library's own names, lowered from the tree (lower-tree.h): the calls and values only the
 * library's visitors use (lower-protocol.c, ta_compile_visitor; their sources are array-visitors.xsl's).
 * A program's function never reaches them: each is a name that resolves to nothing, read in a body
 * the library compiles (ta_body.library). */
#include "lower-tree.h"

/* What a library call lowers to. */
typedef enum {
    TA_LIBRARY_REQUIRE_CALLABLE, /* requireCallable(f): a TypeError unless f is callable. */
    TA_LIBRARY_INVOKE, /* invokeCallback(receiver, callee, ...arguments): a call through the dispatch driver. */
    TA_LIBRARY_SPECIES_RESULT, /* speciesResult(list, length): the species visitor (makeResult). */
    TA_LIBRARY_DEFAULT_SPECIES, /* defaultSpecies(list): the list's constructor is %Array%. */
    TA_LIBRARY_DEFINE_RESULT, /* defineResult(out, index, value): CreateDataPropertyOrThrow. */
    TA_LIBRARY_EMPTY_REDUCE, /* failEmptyReduce(): the TypeError of a reduce with no value. */
    TA_LIBRARY_LIBRARY_VISIT, /* libraryVisit(a, b, c, d): a stub's call of the library image's visitor. */
    TA_LIBRARY_PROMISE_OPERATION, /* promiseOperation(a, b, c): the promise drivers' operations. */
    TA_LIBRARY_NUMERIC_REDUCER, /* numericReducer(total, element, index): the reducer a numeric visitor specializes. */
    TA_LIBRARY_NUMBER_SPAN, /* numberSpan(list, index, reverse): how many numbers follow index. */
    TA_LIBRARY_HOST_EXCHANGE, /* exchange(method, args): tinyscript:host's request, a host effect. */
    TA_LIBRARY_HOST_EXCHANGE_ASYNC, /* exchangeAsync(method, args, [resolve, reject]): requestAsync's frame. */
    TA_LIBRARY_HOST_NOTIFY, /* notifyHost(method, args): notify's frame. */
    TA_LIBRARY_COMPILE_SOURCE, /* compileSource(parameters, body): tinyscript:compiler's compile. */
    TA_LIBRARY_EVALUATE_SOURCE, /* evaluateSource(source): tinyscript:compiler's evaluateScript. */
    TA_LIBRARY_JSON_PARSE, /* JSON.parse(text, ...): the native's parse, never the live member (d-patched-builtins). */
    TA_LIBRARY_JSON_STRINGIFY, /* JSON.stringify(value, ...): the native's, never the live member. */
    TA_LIBRARY_LOWERED, /* A lowered member the wider visitor links by its name. */
    TA_LIBRARY_KINDS
} ta_library_kind;

static const struct {
    const char *name;
    uint8_t kind;
    uint8_t arguments; /* UINT8_MAX: any number. */
} ta_library_calls[] = {
    {"requireCallable", TA_LIBRARY_REQUIRE_CALLABLE, 1},
    {"invokeCallback", TA_LIBRARY_INVOKE, UINT8_MAX},
    {"speciesResult", TA_LIBRARY_SPECIES_RESULT, 2},
    {"defaultSpecies", TA_LIBRARY_DEFAULT_SPECIES, 1},
    {"defineResult", TA_LIBRARY_DEFINE_RESULT, 3},
    {"failEmptyReduce", TA_LIBRARY_EMPTY_REDUCE, 0},
    {"libraryVisit", TA_LIBRARY_LIBRARY_VISIT, 4},
    {"promiseOperation", TA_LIBRARY_PROMISE_OPERATION, 3},
    {"numericReducer", TA_LIBRARY_NUMERIC_REDUCER, 3},
    {"numberSpan", TA_LIBRARY_NUMBER_SPAN, 3},
    {"exchange", TA_LIBRARY_HOST_EXCHANGE, 2},
    {"exchangeAsync", TA_LIBRARY_HOST_EXCHANGE_ASYNC, 3},
    {"notifyHost", TA_LIBRARY_HOST_NOTIFY, 2},
    {"compileSource", TA_LIBRARY_COMPILE_SOURCE, 2},
    {"evaluateSource", TA_LIBRARY_EVALUATE_SOURCE, 1},
    {"JSON.parse", TA_LIBRARY_JSON_PARSE, UINT8_MAX}, /* Found by ta_library_json, never by a name. */
    {"JSON.stringify", TA_LIBRARY_JSON_STRINGIFY, UINT8_MAX},
};
enum { TA_LIBRARY_CALLS = sizeof ta_library_calls / sizeof ta_library_calls[0] };

/* The text of the source being lowered: tinyscript:host's and tinyscript:compiler's wrappers are
 * told apart by their addresses (imports.c). */
static const uint8_t *ta_library_text(const ta_tree_lowering *lowering)
{
    return lowering->compilation->sources[lowering->place->source_index].text.data;
}

/* Whether the body is the library's: a visitor the library compiles, a function of a driver's
 * module (the promise and async generator drivers, linked as sources of the compilation's own), or
 * a builtin module's wrapper. */
static bool ta_library_body(const ta_tree_lowering *lowering)
{
    const ta_program *program = lowering->program;
    uint32_t source = lowering->place->source_index + 1;
    const uint8_t *text = ta_library_text(lowering);
    return lowering->body->library || (program->promise_source != 0 && source == program->promise_source) ||
        (program->async_generator_source != 0 && source == program->async_generator_source) ||
        text == ta_host_source || text == ta_compiler_source;
}

/* The name at node when it is the library's and resolves to nothing. */
static bool ta_library_name(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, ta_bytes *name)
{
    if (!ta_library_body(lowering) || ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_identifier)
        return false;
    if (ta_tree_resolve(lowering, node).kind != TA_TREE_NAME_NONE) return false;
    *name = ta_tree_text(lowering, node);
    return name->length != 0;
}

/* A call's kind and index (state[0]): a row of ta_library_calls, or TA_LIBRARY_CALLS + a lowered member. */
static bool ta_library_find(const ta_tree_lowering *lowering, ta_bytes name, uint32_t *found)
{
    for (uint32_t row = 0; row < TA_LIBRARY_CALLS; ++row) {
        if (!ta_equal(name, ta_text(ta_library_calls[row].name))) continue;
        uint8_t kind = ta_library_calls[row].kind;
        /* A builtin module's own call, only in its wrapper; its wrapper has no other. */
        const uint8_t *text = ta_library_text(lowering);
        bool wrapper = text == ta_host_source || text == ta_compiler_source;
        bool host = kind == TA_LIBRARY_HOST_EXCHANGE || kind == TA_LIBRARY_HOST_EXCHANGE_ASYNC || kind == TA_LIBRARY_HOST_NOTIFY;
        /* tinyscript:host's requestAsync makes its promise through the promise driver. */
        if (kind == TA_LIBRARY_PROMISE_OPERATION && text == ta_host_source) {
            *found = row;
            return true;
        }
        if (host ? text != ta_host_source :
            kind == TA_LIBRARY_COMPILE_SOURCE || kind == TA_LIBRARY_EVALUATE_SOURCE ? text != ta_compiler_source : wrapper)
            return false;
        /* A numeric visitor's own names: only in the visitor that specializes a reducer. */
        if ((kind == TA_LIBRARY_NUMERIC_REDUCER || kind == TA_LIBRARY_NUMBER_SPAN) && lowering->body->reducer == 0) return false;
        *found = row;
        return true;
    }
    for (uint32_t member = 0; member < TA_LOWERED_COUNT; ++member) {
        if (!ta_lowered_visitors[member].wide || !ta_equal(name, ta_text(ta_lowered_visitors[member].name))) continue;
        *found = TA_LIBRARY_CALLS + member;
        return true;
    }
    return false;
}

/* JSON.parse(...) and JSON.stringify(...) in a library body, its first two tails after head: the row
 * of the call that never reads the live member, so a spy that calls the original does not recurse
 * (d-patched-builtins). */
static bool ta_library_json(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head, uint32_t *found)
{
    tinyparse_tree_cursor_storage tail = *head, property, arguments;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    do if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    property = tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_property, &property) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&property) != TA_GRAMMAR_identifier_name) return false;
    tinyparse_tree_cursor_storage dot = tail;
    if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&dot) ||
        ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&dot) != TA_GRAMMAR_TOKEN_DOT) return false;
    ta_bytes member = ta_tree_text(lowering, &property);
    const char *wanted = ta_equal(member, ta_text("parse")) ? "JSON.parse" : ta_equal(member, ta_text("stringify")) ? "JSON.stringify" : NULL;
    if (wanted == NULL) return false;
    do if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    arguments = tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments)) return false;
    for (uint32_t row = 0; row < TA_LIBRARY_CALLS; ++row)
        if (ta_equal(ta_text(ta_library_calls[row].name), ta_text(wanted))) return *found = row, true;
    return false;
}

/* Whether evaluating the expression at node can run no code of the program's: a name, a literal,
 * this, a function, or an array or object literal of them (no computed key, no spread). A program's
 * JSON call checks its member after its arguments (TA_INTRINSIC_JSON_*), which is the same as before
 * them only when the arguments cannot replace the member. */
static bool ta_library_pure(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint32_t depth)
{
    const ta_syntax *syntax = lowering->syntax;
    ta_grammar_symbol symbol = ta_symbol(syntax, (const tinyparse_tree_cursor *)node);
    switch (symbol) {
    case TA_GRAMMAR_identifier: case TA_GRAMMAR_number: case TA_GRAMMAR_string: case TA_GRAMMAR_kw_null: case TA_GRAMMAR_null:
    case TA_GRAMMAR_kw_true: case TA_GRAMMAR_kw_false: case TA_GRAMMAR_true: case TA_GRAMMAR_false: case TA_GRAMMAR_kw_this:
    case TA_GRAMMAR_arrow_function: case TA_GRAMMAR_function_expression:
        return true;
    case TA_GRAMMAR_template_string: {
        tinyparse_tree_cursor_storage part = *node;
        if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&part)) return true;
        do if (ta_symbol(syntax, (tinyparse_tree_cursor *)&part) == TA_GRAMMAR_template_substitution) return false;
        while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&part));
        return true;
    }
    case TA_GRAMMAR_array: case TA_GRAMMAR_object: {
        if (depth > 8) return false;
        tinyparse_tree_cursor_storage element = *node;
        tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&element;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return true;
        do {
            ta_grammar_symbol part = ta_symbol(syntax, cursor);
            if (part != TA_GRAMMAR_array_element && part != TA_GRAMMAR_object_member) continue;
            tinyparse_tree_cursor_storage inner = element;
            if (!tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&inner)) continue;
            ta_grammar_symbol kind = ta_symbol(syntax, (tinyparse_tree_cursor *)&inner);
            if (part == TA_GRAMMAR_object_member && ta_field(syntax, (tinyparse_tree_cursor *)&inner) == TA_GRAMMAR_FIELD_shorthand) {
                tinyparse_tree_cursor_storage rest = inner; /* { a } but not { a = 1 } */
                if (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&rest)) return false;
                continue;
            }
            if (kind == TA_GRAMMAR_pair) {
                tinyparse_tree_cursor_storage key = inner, value = inner, computed;
                if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_key, &key) || !ta_tree_child(lowering, TA_GRAMMAR_FIELD_value, &value)) return false;
                computed = key;
                if (tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&computed) &&
                    ta_symbol(syntax, (tinyparse_tree_cursor *)&computed) == TA_GRAMMAR_computed_property_name) return false;
                if (!ta_library_pure(lowering, &value, depth + 1)) return false;
                continue;
            }
            if (part == TA_GRAMMAR_object_member || !ta_library_pure(lowering, &inner, depth + 1)) return false;
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        return true;
    }
    default:
        return false;
    }
}

/* A program's JSON.parse(text), JSON the realm's (no binding of the source names it), its argument
 * one that runs no code: the row of its JSON call, lowered to the intrinsic that parses while the
 * member is the original and calls the live member once it is replaced (d-patched-builtins). */
static bool ta_library_program_json(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *head, uint32_t *found)
{
    if (ta_library_body(lowering) || ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)head) != TA_GRAMMAR_identifier ||
        !ta_equal(ta_tree_text(lowering, head), ta_text("JSON")) || ta_tree_resolve(lowering, head).kind != TA_TREE_NAME_NONE ||
        ta_tree_session_name(lowering, ta_text("JSON")).kind == TA_TREE_NAME_SESSION || !ta_library_json(lowering, head, found))
        return false;
    tinyparse_tree_cursor_storage tail = *head, arguments;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    for (uint32_t tails = 0; tails < 2;) {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
        tails += ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_call_tail;
    }
    arguments = tail;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_arguments, &arguments) ||
        !tinyparse_tree_cursor_goto_first_child((tinyparse_tree_cursor *)&arguments)) return false;
    uint32_t count = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&arguments);
        if (symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS ||
            symbol == TA_GRAMMAR_TOKEN_COMMA || symbol == TA_GRAMMAR_Space || symbol == TA_GRAMMAR_line_comment ||
            symbol == TA_GRAMMAR_block_comment) continue;
        if (!ta_library_pure(lowering, &arguments, 0)) return false;
        ++count;
    } while (tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&arguments));
    /* Only JSON.parse(text): the native finishes every such call (a text whose conversion is guest
     * code stops as the generic call does). A reviver, a replacer, a toJSON or an accessor is guest
     * code the native routes to the library's body (ta_call_native), which the intrinsics do not:
     * those calls stay generic. */
    return ta_library_calls[*found].kind == TA_LIBRARY_JSON_PARSE && count == 1;
}

bool ta_tree_library_callee(ta_tree_lowering *lowering, ta_tree_frame *frame)
{
    tinyparse_tree_cursor_storage head = frame->node;
    ta_bytes name;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_head, &head)) return false;
    if (ta_library_program_json(lowering, &head, &frame->state[0])) return true;
    if (!ta_library_name(lowering, &head, &name)) return false;
    if (ta_equal(name, ta_text("JSON"))) return ta_library_json(lowering, &head, &frame->state[0]);
    /* The first tail after the name is its call. */
    tinyparse_tree_cursor_storage tail = head;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&tail;
    do {
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    } while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_call_tail);
    if (!tinyparse_tree_cursor_goto_first_child(cursor) || ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_arguments) return false;
    return ta_library_find(lowering, name, &frame->state[0]);
}

static uint32_t ta_library_intrinsic(ta_ir *ir, const ta_ir_call_intrinsic_fields *fields)
{
    return ta_ir_call_intrinsic(ir, *fields);
}

/* What ta_library_tagged boxes: the call's values and its throw site. */
typedef struct {
    ta_ir_children values;
    uint32_t site;
} ta_library_values;

/* Each argument tagged: a scalar boxed, anything else refused. */
static bool ta_library_tagged(ta_ir *ir, const ta_library_values *input, uint32_t *arguments)
{
    ta_ir_children values = input->values;
    uint32_t site = input->site;
    for (uint32_t index = 0; index < values.count; ++index) {
        uint32_t value = values.nodes[index];
        uint8_t type = ir->nodes[value].type;
        if (type == TA_IR_NEVER) return false;
        arguments[index] = type == TA_DYNAMIC ? value : ta_ir_box(ir, value, site);
    }
    return true;
}

static uint32_t ta_library_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

/* invokeCallback(receiver, callee, ...): the dispatch driver's call, its arguments padded with
 * undefined up to the image's frame width, then their count. */
static uint32_t ta_library_invoke(ta_tree_lowering *lowering, ta_ir_children tagged, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t count = tagged.count;
    uint32_t arity = lowering->program->arity;
    if (count < 2 || count - 2 > arity || arity + 3 > TA_MAX_OPERANDS) return 0;
    uint32_t arguments[TA_MAX_OPERANDS + 3];
    for (uint32_t index = 0; index < count; ++index) arguments[index] = tagged.nodes[index];
    for (uint32_t index = count - 2; index < arity; ++index) arguments[2 + index] = ta_library_undefined(ir);
    arguments[2 + arity] = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(count - 2), .type = TA_BOOLEAN});
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = TA_CALL_DISPATCH, .type = TA_DYNAMIC,
        .site = site, .arguments = {arguments, arity + 3}});
}

/* numericReducer(total, element, index): the reducer's definition, given as many of the three
 * numbers as it takes. */
static uint32_t ta_library_reducer(ta_tree_lowering *lowering, ta_ir_children values, uint32_t site)
{
    ta_ir *ir = &lowering->ir;
    uint32_t definition = lowering->body->reducer - 1;
    const ta_function *reducer = &lowering->program->functions[definition];
    if (values.count != 3 || reducer->parameter_count > 3) return 0;
    for (uint32_t index = 0; index < reducer->parameter_count; ++index)
        if (ir->nodes[values.nodes[index]].type != TA_NUMBER || reducer->parameter_types[index] != TA_NUMBER) return 0;
    return ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = definition, .type = TA_NUMBER,
        .site = site, .arguments = {values.nodes, reducer->parameter_count}});
}

bool ta_tree_library_call(ta_tree_lowering *lowering, const ta_tree_frame *frame, uint32_t row)
{
    ta_ir *ir = &lowering->ir;
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t site = ta_tree_site(lowering, &frame->node);
    uint32_t tagged[TA_MAX_OPERANDS + 3];
    if (values.count > TA_MAX_OPERANDS) return false;
    if (row >= TA_LIBRARY_CALLS) { /* The wider visitor's lowered member: (list, callback, option), tagged. */
        if (values.count != 3 || !ta_library_tagged(ir, &(ta_library_values){values, site}, tagged)) return false;
        return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = lowering->program->wide_lowered[row - TA_LIBRARY_CALLS], .type = TA_DYNAMIC, .site = site,
            .arguments = {tagged, 3}}));
    }
    uint8_t kind = ta_library_calls[row].kind;
    if (ta_library_calls[row].arguments != UINT8_MAX && values.count != ta_library_calls[row].arguments) return false;
    if (kind == TA_LIBRARY_NUMERIC_REDUCER) {
        uint32_t call = ta_library_reducer(lowering, values, site);
        return call != 0 && ta_tree_push(lowering, call);
    }
    if (kind == TA_LIBRARY_SPECIES_RESULT) { /* (list, length): the species visitor's own signature, tagged and a number. */
        if (ir->nodes[values.nodes[1]].type != TA_NUMBER || !ta_library_tagged(ir, &(ta_library_values){{values.nodes, 1}, site}, tagged))
            return false;
        tagged[1] = values.nodes[1];
        return ta_tree_push(lowering, ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
            .definition = lowering->program->species_result, .type = TA_DYNAMIC, .site = site, .arguments = {tagged, 2}}));
    }
    if (kind == TA_LIBRARY_NUMBER_SPAN) { /* (list, index, reverse): an array, a number, a boolean. */
        if (ir->nodes[values.nodes[0]].type != TA_ARRAY || ir->nodes[values.nodes[1]].type != TA_NUMBER ||
            ir->nodes[values.nodes[2]].type != TA_BOOLEAN) return false;
        return ta_tree_push(lowering, ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_ARRAY_NUMBER_SPAN, .type = TA_NUMBER, .site = site, .arguments = values}));
    }
    if (!ta_library_tagged(ir, &(ta_library_values){values, site}, tagged)) return false;
    ta_ir_children arguments = {tagged, values.count};
    uint32_t call = 0;
    switch (kind) {
    case TA_LIBRARY_REQUIRE_CALLABLE:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_DISPATCH_SLOT,
            .type = TA_BOOLEAN, .site = site, .arguments = arguments});
        break;
    case TA_LIBRARY_INVOKE: call = ta_library_invoke(lowering, (ta_ir_children){tagged, values.count}, site); break;
    case TA_LIBRARY_EVALUATE_SOURCE: { /* The evaluate_script native's call, with undefined as its receiver. */
        uint32_t invoked[3] = {ta_library_undefined(ir), ta_ir_i64_const(ir, (ta_ir_i64_const_fields){
            .i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_EVALUATE_SCRIPT, .type = TA_DYNAMIC}), tagged[0]};
        call = ta_library_invoke(lowering, (ta_ir_children){invoked, 3}, site);
        break;
    }
    case TA_LIBRARY_DEFAULT_SPECIES:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_DEFAULT_SPECIES,
            .type = TA_BOOLEAN, .site = site, .arguments = arguments});
        break;
    case TA_LIBRARY_DEFINE_RESULT:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ARRAY_DEFINE_ELEMENT,
            .type = TA_DYNAMIC, .site = site, .arguments = arguments});
        break;
    case TA_LIBRARY_EMPTY_REDUCE: /* It throws; its i32 is never read. */
        call = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = TA_INTRINSIC_EMPTY_REDUCE, .type = TA_BOOLEAN, .site = site})});
        break;
    case TA_LIBRARY_LIBRARY_VISIT:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_LIBRARY_VISIT,
            .type = TA_DYNAMIC, .site = site, .arguments = arguments});
        break;
    case TA_LIBRARY_PROMISE_OPERATION:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROMISE_OPERATION,
            .type = TA_DYNAMIC, .site = site, .arguments = arguments});
        break;
    case TA_LIBRARY_JSON_PARSE:
    case TA_LIBRARY_JSON_STRINGIFY: { /* The native's arguments, as written, padded with undefined. */
        bool parse = kind == TA_LIBRARY_JSON_PARSE;
        uint32_t count = parse ? 2u : 3u;
        if (values.count > count || values.count == 0) return false;
        for (uint32_t index = values.count; index < count; ++index) tagged[index] = ta_library_undefined(ir);
        /* A library body's never redirects; a program's names how many arguments were written. */
        uint32_t intrinsic = ta_library_body(lowering) ? (parse ? TA_INTRINSIC_JSON_PARSE_LIBRARY : TA_INTRINSIC_JSON_STRINGIFY_LIBRARY) :
            parse ? (values.count == 1 ? TA_INTRINSIC_JSON_PARSE : TA_INTRINSIC_JSON_PARSE_TWO) :
            values.count == 1 ? TA_INTRINSIC_JSON_STRINGIFY : values.count == 2 ? TA_INTRINSIC_JSON_STRINGIFY_TWO :
            TA_INTRINSIC_JSON_STRINGIFY_THREE;
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){.intrinsic = intrinsic, .type = TA_DYNAMIC, .site = site,
            .arguments = {tagged, count}});
        break;
    }
    case TA_LIBRARY_HOST_EXCHANGE:
    case TA_LIBRARY_HOST_EXCHANGE_ASYNC:
    case TA_LIBRARY_HOST_NOTIFY:
    case TA_LIBRARY_COMPILE_SOURCE:
        call = ta_library_intrinsic(ir, &(ta_ir_call_intrinsic_fields){
            .intrinsic = kind == TA_LIBRARY_HOST_EXCHANGE ? TA_INTRINSIC_HOST_REQUEST :
                kind == TA_LIBRARY_HOST_EXCHANGE_ASYNC ? TA_INTRINSIC_HOST_REQUEST_ASYNC :
                kind == TA_LIBRARY_HOST_NOTIFY ? TA_INTRINSIC_HOST_NOTIFY : TA_INTRINSIC_COMPILE_SOURCE,
            .type = TA_DYNAMIC, .site = site, .arguments = arguments});
        break;
    default: return false;
    }
    return call != 0 && ta_tree_push(lowering, call);
}

uint32_t ta_tree_library_value(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    ta_bytes name;
    if (!ta_library_name(lowering, node, &name)) return 0;
    ta_ir *ir = &lowering->ir;
    if (ta_equal(name, ta_text("speciesKey")))
        return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_WELL_KNOWN_SPECIES, .type = TA_SYMBOL});
    if (ta_equal(name, ta_text("proxySlots"))) /* A Proxy's target and handler, for its internal methods' bodies. */
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROXY_SLOTS, .type = TA_DYNAMIC});
    if (ta_equal(name, ta_text("regexpExec"))) /* %RegExp.prototype.exec%, which no program can replace. */
        return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_NATIVE) | TA_NATIVE_PROTO_REGEXP_EXEC,
            .type = TA_DYNAMIC});
    return 0;
}
