#include "internal.h"
#include "bigint.h"
#include "number.h"
#include "instructions.inc"
#include "array-visitors.inc"

typedef struct {
    ta_compilation *compilation;
    const ta_tokens *source;
    uint32_t source_index;
    uint32_t position;
} ta_reader;

typedef struct {
    uint32_t source;
    uint32_t target;
    ta_bytes original;
    ta_bytes name;
} ta_import;

typedef struct ta_call_site {
    struct ta_call_site *previous;
    uint8_t *operand;
    uint32_t function;
} ta_call_site;

typedef struct {
    ta_bytes name;
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
    bool writable;
} ta_capture;

typedef struct ta_class_field {
    struct ta_class_field *next;
    uint32_t index, after, initializer;
    uint8_t kind;
    bool name_value;
} ta_class_field;

typedef struct {
    ta_function source;
    ta_class_field *fields;
    uint32_t owner, after, capture_count, named_class;
    ta_capture *captures;
    bool arrow, expression, declaration, implicit_derived, method, home, initializer, static_block;
} ta_lexical;

/* A private numeric environment can live in its owner's WASM frame. A seed
 * refers to a factory argument, or holds the value of a numeric literal. */
typedef struct { uint32_t argument; double number; } ta_capture_seed;
typedef struct {
    ta_function code;
    uint32_t arguments, captures;
    ta_capture_seed seeds[TA_MAX_PARAMETERS];
} ta_private_worker;

typedef struct ta_module_step {
    struct ta_module_step *next;
    const ta_module_binding *binding;
    uint32_t begin, end;
} ta_module_step;

typedef struct ta_dependency {
    struct ta_dependency *next;
    uint32_t source;
} ta_dependency;

typedef struct {
    ta_module_step *first, *last;
    ta_dependency *dependency, *last_dependency;
} ta_module_plan;

typedef struct ta_compiled_pattern {
    struct ta_compiled_pattern *next;
    ta_bytes source; /* UTF-8 bytes for compilation and duplicate detection. */
    uint32_t spelling, descriptor;
    bool fold, string_argument;
} ta_compiled_pattern;

typedef struct {
    ta_module_binding *bindings, *last_binding;
    ta_module_plan *plans;
    uint32_t binding_count, flag_count, start_function;
    bool evaluate_modules, script_entries, regex_objects, needs_descriptors;
    ta_compiled_pattern *patterns;
    ta_function functions[TA_MAX_FUNCTIONS];
    uint8_t assumed_results[TA_MAX_FUNCTIONS];
    ta_import imports[TA_MAX_FUNCTIONS];
    ta_tokens *sources;
    uint32_t function_count;
    uint32_t definitions, closure_count, array_visitor, species_result;
    bool dynamic_visitors;
    ta_lexical *closures[TA_MAX_FUNCTIONS];
    ta_private_worker *workers[TA_MAX_FUNCTIONS];
    uint32_t import_count;
    uint32_t modules[TA_MAX_FUNCTIONS];
    bool wanted[TA_MAX_FUNCTIONS];
    uint32_t module_count;
    bool input_memory;
    bool export_memory;
    bool exception_tag;
    uint16_t intrinsics[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint16_t intrinsic_slots[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint32_t intrinsic_count;
    ta_call_site *calls;
    bool addressed[TA_MAX_FUNCTIONS];
    uint32_t table_functions[TA_MAX_FUNCTIONS + TA_FIRST_GUEST_SLOT];
    uint32_t table_count;
    uint32_t arity;
    uint32_t dispatch, construct, definition_driver, own_value_driver, iterable_driver;
    uint16_t coercions[TA_ALL_INTRINSICS];
    ta_arena *scratch;
    uint32_t literal_offsets[256]; /* One-based offsets of interned UTF-16 records. */
    const ta_image_layout *layouts, *layout_buckets[64];
    ta_buffer data;
    ta_buffer code;
} ta_program;

/* One-based definition indices; zero means the call target is unknown. */
typedef struct { uint16_t first, second; } ta_targets;

typedef struct {
    ta_bytes name;
    uint32_t slot;
    uint8_t type;
    bool writable;
    ta_targets targets;
    bool cell;
    uint32_t declaration; /* One-based lexical declaration token, or UINT32_MAX for var. */
    uint16_t worker; /* One-based factory id when the environment stays in this frame. */
    bool module;
    uint32_t flag;
    bool imported;
    bool global; /* slot names an interned global object property. */
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
} ta_binding;

typedef struct ta_cleanup {
    struct ta_cleanup *parent;
    uint32_t label;
    uint32_t value;
    uint32_t kind;
    uint32_t return_slot; /* One-based, allocated only for a value returned through finally. */
    bool returns;
    bool breaks;
    bool continues;
} ta_cleanup;

typedef struct ta_loop {
    struct ta_loop *parent;
    uint32_t stop;
    uint32_t next;
    bool breaks;
} ta_loop;

typedef struct {
    ta_function *function;
    const ta_function *generic_source;
    uint32_t owner;
    ta_lexical *lexical;
    ta_cleanup *cleanup;
    ta_loop *loop;
    uint32_t labels;
    uint32_t temporary_slots[4]; /* One-based scratch slots for Number and managed references. */
    uint8_t argument_slots[TA_MAX_LOCALS];
    uint32_t argument_slot_count;
    ta_binding bindings[TA_MAX_LOCALS];
    uint32_t binding_count;
    bool saw_return;
    bool widen_result, widen_local;
    bool private_disabled, retry_private;
    bool original_intrinsics, effectful;
    bool library;
    uint32_t reducer; /* One-based proven scalar callback for the linked library body. */
    ta_bytes initializing;
    ta_program *program;
    ta_writer writer;
} ta_body;

enum { TA_GROUP, TA_TEMPLATE_GROUP, TA_FUNCTION_CALL, TA_PRIVATE_CALL, TA_MATH_CALL, TA_NUMBER_CALL, TA_CONVERSION_CALL, TA_OBJECT_CALL, TA_METHOD_CALL, TA_BUILTIN_CALL, TA_CONSTRUCT_CALL, TA_VISITOR_CALL, TA_CONCAT_CALL, TA_APPLY_CALL, TA_REDUCER_CALL, TA_REGEX_CALL, TA_COLLECTION_CONSTRUCTOR, TA_COLLECTION_CALL, TA_RECEIVER_CALL, TA_ARRAY_CALL, TA_CLASS_HERITAGE, TA_CLASS_LITERAL, TA_OBJECT_LITERAL, TA_SUPER_KEY, TA_ARRAY_LITERAL, TA_ARRAY_INDEX, TA_OPTIONAL_CHAIN, TA_NEW_TARGET, TA_CONSEQUENT, TA_UNARY, TA_BINARY, TA_YIELD_EXPRESSION, TA_SHORT_CIRCUIT, TA_ALTERNATE, TA_DELETE_EXPRESSION, TA_VOID_EXPRESSION, TA_NUMERIC_PLUS, TA_TYPEOF, TA_NULLISH, TA_ARRAY_WRITE };

/* A fallback whose left operand is known to exist is checked by the
 * compiler, then all contributions from the fallback are discarded. */
typedef struct {
    bool addressed[TA_MAX_FUNCTIONS];
    const ta_image_layout *layouts;
    size_t arena_used;
    size_t code_length;
    size_t data_length;
    ta_call_site *calls;
    uint32_t intrinsic_count;
    uint32_t local_count;
    uint32_t temporary_slots[4];
    uint32_t argument_slot_count;
    bool input_memory;
    bool export_memory;
} ta_emission_mark;

typedef struct {
    uint8_t kind;
    uint8_t opcode;
    uint8_t precedence;
    uint8_t value_type;
    uint32_t base;
    uint32_t function;
    uint32_t commas;
    uint32_t saved_slot;
    ta_targets targets;
    size_t code_start;
    size_t branch_end;
    union { ta_emission_mark *fallback; ta_regex_table *matcher; };
    uint8_t accessor;
    bool bare_call;
    ta_class_field *field;
    bool has_object; /* Object literal under construction on the operand stack. */
} ta_operator;

typedef struct {
    ta_operator operators[TA_MAX_LOCALS];
    uint8_t types[TA_MAX_LOCALS];
    uint32_t count;
    uint32_t depth;
    bool wants_operand;
    uint32_t shape_field; /* Token immediately after an annotated parameter and dot. */
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
    uint32_t reference_call; /* One-based opening parenthesis of a delayed method call. */
} ta_expression;

static ta_token ta_peek(const ta_reader *reader)
{
    if (reader->position < reader->source->count)
        return reader->source->tokens[reader->position];
    return (ta_token){.offset = (uint32_t)reader->compilation->sources[reader->source_index].text.length};
}

static bool ta_is(ta_token token, const char *spelling)
{
    return token.kind < TA_TEMPLATE_CHUNK && ta_equal(token.text, ta_text(spelling));
}

static bool ta_take(ta_reader *reader, const char *spelling)
{
    if (!ta_is(ta_peek(reader), spelling)) return false;
    ++reader->position;
    return true;
}

static bool ta_error(ta_reader *reader, const char *message)
{
    ta_fail(reader->compilation, TA_TINYSCRIPT_UNSUPPORTED,
            (ta_tinyscript_diagnostic){message, reader->source_index, ta_peek(reader).offset});
    return false;
}

static bool ta_expect(ta_reader *reader, const char *spelling)
{
    return ta_take(reader, spelling) || ta_error(reader, "unexpected token in supported syntax");
}

static bool ta_identifier(ta_reader *reader, ta_bytes *name)
{
    static const char *const reserved[] = {
        "if", "else", "return", "while", "function", "import", "export", "let", "const",
        "true", "false", "var", "break", "continue", "class", "new", "this", "super",
        "await", "yield", "null", "throw", "try", "for", "switch", "with", "debugger", "enum",
    };
    ta_token token = ta_peek(reader);
    if (token.kind != TA_WORD || token.text.length == 0) return ta_error(reader, "expected identifier");
    for (size_t index = 0; index < sizeof reserved / sizeof reserved[0]; ++index)
        if (ta_is(token, reserved[index])) return ta_error(reader, "reserved word in binding");
    ++reader->position;
    *name = token.text;
    return true;
}

static bool ta_collection_types(ta_reader *reader, bool map)
{
    if (!ta_take(reader, "<")) return true;
    unsigned count = map ? 2u : 1u;
    for (unsigned i = 0; i < count; ++i) {
        if (i && !ta_expect(reader, ",")) return false;
        do {
            if (!(ta_take(reader, "number") || ta_take(reader, "string") || ta_take(reader, "boolean") ||
                  ta_take(reader, "bigint") || ta_take(reader, "null") || ta_take(reader, "undefined") ||
                  ta_take(reader, "unknown") || ta_take(reader, "any") || ta_take(reader, "object") || ta_take(reader, "symbol")))
                return ta_error(reader, "unsupported collection type argument");
        } while (ta_take(reader, "|"));
    }
    return ta_expect(reader, ">");
}

static uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset);

static const ta_ts_declaration *ta_type_name_lookup(const ta_tokens *source, const ta_token *type, bool *ambiguous)
{
    const ta_ts_declaration *best = NULL;
    bool duplicate = false;
    for (const ta_ts_declaration *decl = source->type_names; decl; decl = decl->next) {
        if (!ta_equal(decl->name, type->text) ||
            (decl->scope_end && (type->offset < decl->scope_begin || type->offset >= decl->scope_end))) continue;
        if (!best || (decl->scope_end && (!best->scope_end || decl->scope_begin > best->scope_begin))) {
            best = decl;
            duplicate = false;
        } else if (decl->scope_end == best->scope_end && decl->scope_begin == best->scope_begin) duplicate = true;
    }
    if (ambiguous) *ambiguous = duplicate;
    return best;
}

static void ta_skip_type_span(ta_reader *reader, unsigned kind)
{
    ta_token token = ta_peek(reader);
    if (token.type_fact == kind) reader->position = ta_token_at_byte(reader, token.type_end);
}

/* These utilities preserve property names. Optionality and readonly only
 * change static typing, so all three retain the same checked prediction. */
static const ta_tinyscript_record_layout *ta_host_layout(const ta_reader *reader, ta_bytes function_name, ta_bytes binding)
{
    const ta_tinyscript_compile_request *request = reader->compilation->request;
    for (uint32_t i = 0; i < request->layout_count; ++i) {
        const ta_tinyscript_record_layout *layout = &request->layouts[i];
        if (layout->source == reader->source_index && ta_equal(layout->binding, binding) &&
            ta_equal(layout->function_name, function_name)) return layout;
    }
    return NULL;
}

static int32_t ta_host_slot(const ta_tinyscript_record_layout *layout, ta_bytes field)
{
    if (layout) {
        for (uint32_t i = 0; i < layout->field_count; ++i)
            if (ta_equal(field, layout->fields[i])) return (int32_t)i;
    }
    return -1;
}

static bool ta_shape_utility(ta_token token)
{
    return ta_is(token, "Partial") || ta_is(token, "Required") || ta_is(token, "Readonly");
}

/* Keep the original intersection or named reference. Member lookup can
 * expand its declaration in source order without losing sibling types. */
static const ta_token *ta_annotation_shape(const ta_reader *reader, const ta_token *type)
{
    if (type->type_fact == TA_TS_OBJECT) return type;
    if (!type->identifier) return NULL;
    bool ambiguous = false;
    const ta_ts_declaration *decl = ta_type_name_lookup(reader->source, type, &ambiguous);
    if (decl) return !ambiguous && decl->target ? type : NULL;
    return (ta_is(*type, "Record") || ta_shape_utility(*type)) && type + 1 < reader->source->tokens + reader->source->count &&
           type[1].type_fact == TA_TS_ARGUMENTS ? type : NULL;
}

/* A nested hint belongs to the field's declared or literal value. Each
 * member access checks its receiver independently, including after a miss
 * that obtained the nested object from the prototype. */
static const ta_token *ta_nested_shape(const ta_reader *reader, const ta_token *field)
{
    const ta_token *at = field + 1;
    if (at->offset < field->type_end && ta_is(*at, "?")) ++at;
    if (at->offset >= field->type_end || !ta_is(*at, ":")) return NULL;
    ++at;
    if (at->offset >= field->type_end) return NULL;
    if (field->type_fact == TA_LITERAL_MEMBER)
        return at->type_fact == TA_LITERAL_LAYOUT && at->type_end == field->type_end ? at : NULL;
    if (ta_after_record_type(reader->source, at)[-1].source_end != field->type_end) return NULL;
    return ta_annotation_shape(reader, at);
}

typedef struct {
    ta_bytes names[TA_LITERAL_FIELDS];
    unsigned count;
    ta_bytes wanted;
    int32_t slot;
    const ta_token *member;
} ta_slot_hints;

static ta_bytes ta_hint_key(const ta_token *name)
{
    ta_bytes key = name->text;
    if (name->kind == TA_LITERAL_STRING && key.length >= 2) return (ta_bytes){key.data + 1, key.length - 2};
    return key;
}

static void ta_suggest_field(ta_slot_hints *hints, const ta_token *name, const ta_token *member)
{
    ta_bytes key = ta_hint_key(name);
    unsigned slot = 0;
    while (slot < hints->count && !ta_equal(hints->names[slot], key)) ++slot;
    if (slot == TA_LITERAL_FIELDS) return;
    if (slot == hints->count) hints->names[hints->count++] = key;
    if (ta_equal(key, hints->wanted)) {
        hints->slot = (int32_t)slot;
        hints->member = member; /* A derived declaration may refine the nested type. */
    }
}

static bool ta_object_field_hints(ta_slot_hints *hints, const ta_token *shape)
{
    for (const ta_token *at = shape + 1; at->offset < shape->type_end;) {
        if (at->type_fact != TA_TS_FIELD && at->type_fact != TA_TS_OTHER_MEMBER && at->type_fact != TA_LITERAL_MEMBER) {
            if (at->source_end == shape->type_end) break;
            ++at;
            continue;
        }
        if (at->type_fact == TA_LITERAL_MEMBER &&
            ((at->kind != TA_WORD && at->kind != TA_LITERAL_STRING) || ta_equal(ta_hint_key(at), ta_text("__proto__"))))
            return false; /* Spread/computed names can contribute any number of actual slots. */
        if (at->type_fact != TA_TS_OTHER_MEMBER && (at->kind == TA_WORD || at->kind == TA_LITERAL_STRING))
            ta_suggest_field(hints, at, at);
        uint32_t end = at->type_end;
        do { ++at; } while (at->offset < end);
    }
    return true;
}

static bool ta_finite_record_hints(ta_slot_hints *hints, const ta_token *arguments)
{
    for (const ta_token *at = arguments + 1; at->offset < arguments->type_end; at += 2) {
        if (at->kind != TA_LITERAL_STRING) return false;
        ta_suggest_field(hints, at, NULL);
        if (ta_is(at[1], ",")) return true;
        if (!ta_is(at[1], "|")) return false;
    }
    return false;
}

/* Follow type aliases, intersections and heritage in declaration order.
 * An explicit worklist bounds compile work on cyclic or diamond-shaped
 * declaration graphs. Every emitted ordinal still needs a runtime guard. */
static int32_t ta_shape_slot(const ta_tokens *source, const ta_token *shape, ta_token field, const ta_token **member)
{
    typedef struct { const ta_token *first, *next, *end; } ta_type_walk;
    ta_type_walk stack[TA_LITERAL_FIELDS];
    unsigned depth = 1;
    uint32_t budget = source->count;
    ta_slot_hints hints = {.wanted = field.text, .slot = -1};
    stack[0] = (ta_type_walk){shape, shape, ta_after_record_type(source, shape)};
    while (depth) {
        ta_type_walk *frame = &stack[depth - 1];
        if (frame->next == frame->end) { --depth; continue; }
        if (!budget--) return -1;
        const ta_token *at = frame->next;
        frame->next = ta_after_type_atom(source, at);
        if (frame->next < frame->end && (ta_is(*frame->next, "&") || ta_is(*frame->next, ","))) ++frame->next;
        if (at->type_fact == TA_TS_OBJECT || at->type_fact == TA_LITERAL_LAYOUT) {
            if (!ta_object_field_hints(&hints, at)) break; /* Only the known prefix contributes. */
            continue;
        }
        bool ambiguous = false;
        const ta_ts_declaration *decl = ta_type_name_lookup(source, at, &ambiguous);
        if (!decl && ta_is(*at, "Record") && at + 1 < source->tokens + source->count && at[1].type_fact == TA_TS_ARGUMENTS) {
            if (!ta_finite_record_hints(&hints, at + 1)) return -1;
            continue;
        }
        const ta_token *target = decl ? decl->target : NULL;
        if (!decl && ta_shape_utility(*at) && at + 2 < source->tokens + source->count &&
            at[1].type_fact == TA_TS_ARGUMENTS) {
            const ta_token *end = ta_after_record_type(source, at + 2);
            if (end < source->tokens + source->count && ta_is(*end, ">") && end->source_end == at[1].type_end)
                target = at + 2;
        }
        if (!target || ambiguous || depth == TA_LITERAL_FIELDS) return -1;
        for (unsigned i = 0; i < depth; ++i) if (stack[i].first == target) return -1;
        const ta_token *first = target + (target->type_fact == TA_TS_HERITAGE);
        stack[depth++] = (ta_type_walk){target, first, ta_after_record_type(source, target)};
    }
    *member = hints.member;
    return hints.slot;
}

static uint8_t ta_annotation_atom(ta_reader *reader)
{
    ta_token type = ta_peek(reader);
    if (type.identifier && (ta_type_name_lookup(reader->source, &type, NULL) || ta_is(type, "Record") || ta_shape_utility(type))) {
        ++reader->position;
        ta_skip_type_span(reader, TA_TS_ARGUMENTS);
        return TA_DYNAMIC;
    }
    if (ta_take(reader, "Function")) return TA_DYNAMIC;
    if (ta_take(reader, "unknown") || ta_take(reader, "any")) return TA_DYNAMIC;
    if (ta_take(reader, "undefined")) return TA_VOID;
    if (ta_take(reader, "number")) return TA_NUMBER;
    if (ta_take(reader, "bigint")) return TA_BIGINT;
    if (ta_take(reader, "Array")) return ta_collection_types(reader, false) ? TA_ARRAY : 0;
    if (ta_take(reader, "Set")) return ta_collection_types(reader, false) ? TA_SET : 0;
    if (ta_take(reader, "WeakRef")) return ta_collection_types(reader, false) ? TA_WEAK_REF : 0;
    if (ta_take(reader, "WeakMap")) return ta_collection_types(reader, true) ? TA_WEAK_MAP : 0;
    if (ta_take(reader, "WeakSet")) return ta_collection_types(reader, false) ? TA_WEAK_SET : 0;
    if (ta_take(reader, "Map")) return ta_collection_types(reader, true) ? TA_MAP : 0;
    if (ta_take(reader, "boolean")) return TA_BOOLEAN;
    if (ta_take(reader, "null")) return TA_NULL;
    if (ta_take(reader, "void")) return TA_VOID;
    if (ta_take(reader, "object")) return TA_DYNAMIC;
    if (ta_take(reader, "symbol")) return TA_SYMBOL;
    if (ta_take(reader, "string")) return TA_STRING;
    if (type.type_fact == TA_TS_OBJECT) {
        reader->position = ta_token_at_byte(reader, type.type_end);
        return TA_DYNAMIC;
    }
    ta_error(reader, "unsupported type annotation");
    return TA_VOID;
}

static uint8_t ta_annotation_member(ta_reader *reader, bool *arguments)
{
    uint8_t element = ta_annotation_atom(reader);
    uint32_t dimensions = 0;
    while (ta_take(reader, "[")) {
        if (!ta_expect(reader, "]")) return 0;
        ++dimensions;
    }
    if (!dimensions) return element;
    if (arguments && dimensions == 1 && element == TA_STRING) {
        *arguments = true;
        return TA_VOID;
    }
    return TA_ARRAY;
}

static uint8_t ta_annotation(ta_reader *reader, uint8_t fallback, bool *arguments)
{
    if (!ta_take(reader, ":")) return fallback;
    uint8_t type = ta_annotation_member(reader, arguments);
    while (ta_is(ta_peek(reader), "|") || ta_is(ta_peek(reader), "&")) {
        bool intersection = ta_take(reader, "&");
        if (!intersection) ++reader->position;
        if (arguments != NULL && *arguments) {
            ta_error(reader, "main string[] cannot participate in a type union or intersection");
            return 0;
        }
        uint8_t next = ta_annotation_member(reader, NULL);
        if (intersection || next != type) type = TA_DYNAMIC;
    }
    return type;
}

static const ta_token *ta_declared_shape(const ta_reader *reader, uint32_t colon, uint8_t type)
{
    if (type != TA_DYNAMIC || reader->position <= colon + 1) return NULL;
    const ta_token *token = &reader->source->tokens[colon + 1];
    uint32_t end = ta_after_record_type(reader->source, token)[-1].source_end;
    if (reader->source->tokens[reader->position - 1].source_end != end) return NULL;
    return ta_annotation_shape(reader, token);
}

static uint8_t ta_parameter_type(ta_reader *reader, ta_function *function, unsigned index,
                                 uint8_t fallback, bool *arguments)
{
    uint32_t colon = reader->position;
    uint8_t type = ta_annotation(reader, fallback, arguments);
    const ta_token *shape = ta_declared_shape(reader, colon, type);
    if (!shape) return type;
    if (!function->parameter_shapes) {
        size_t bytes = TA_SOURCE_PARAMETERS * sizeof *function->parameter_shapes;
        function->parameter_shapes = ta_allocate(&reader->compilation->arena, bytes, _Alignof(const ta_token *));
        if (!function->parameter_shapes) { ta_error(reader, "parameter shapes exceed workspace"); return 0; }
        ta_zero(function->parameter_shapes, bytes);
    }
    function->parameter_shapes[index] = shape;
    return type;
}

static bool ta_line_break(const ta_reader *reader)
{
    if (reader->position == 0 || reader->position >= reader->source->count) return false;
    ta_token previous = reader->source->tokens[reader->position - 1];
    size_t start = previous.source_end;
    size_t end = ta_peek(reader).offset;
    ta_bytes bytes = reader->compilation->sources[reader->source_index].text;
    return ta_has_line_break(bytes, start, end);
}

static bool ta_same_line_after(const ta_reader *reader)
{
    ta_reader after = *reader;
    ++after.position;
    return !ta_line_break(&after);
}

static bool ta_end_statement(ta_reader *reader)
{
    return ta_take(reader, ";") || ta_is(ta_peek(reader), "}") ||
        ta_peek(reader).text.length == 0 || ta_line_break(reader) ||
        ta_error(reader, "expected a semicolon or line break");
}

static bool ta_signature(ta_reader *reader, ta_function *function)
{
    if (!ta_identifier(reader, &function->name)) return false;
    ta_skip_type_span(reader, TA_TS_PARAMETERS);
    if (!ta_expect(reader, "(")) return false;
    bool plain_arguments = false;
    while (!ta_take(reader, ")")) {
        uint32_t index = function->parameter_count;
        if (index >= TA_SOURCE_PARAMETERS) return ta_error(reader, "too many parameters");
        if (!ta_identifier(reader, &function->parameters[index])) return false;
        for (uint32_t previous = 0; previous < index; ++previous)
            if (ta_equal(function->parameters[previous], function->parameters[index]))
                return ta_error(reader, "duplicate parameter");
        bool arguments = false;
        if (index == 0 && !ta_is(ta_peek(reader), ":") &&
            ta_equal(function->parameters[index], ta_text("args"))) plain_arguments = true;
        if (!ta_is(ta_peek(reader), ":")) function->inferred_parameters |= 1u << index;
        uint8_t type = ta_parameter_type(reader, function, index, TA_NUMBER, index == 0 && ta_equal(function->name, ta_text("main")) ? &arguments : NULL);
        if (reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        if (arguments) {
            if (index != 0 || !ta_equal(function->name, ta_text("main")) || !ta_expect(reader, ")"))
                return ta_error(reader, "only main takes a single string[] parameter");
            function->arguments_main = true;
            break;
        }
        if (type == TA_VOID) return ta_error(reader, "void is not a parameter type");
        function->parameter_types[index] = type;
        ++function->parameter_count;
        if (!ta_take(reader, ",")) {
            if (!ta_expect(reader, ")")) return false;
            break;
        }
    }
    if (function->parameter_count == 1 && function->exported &&
        ta_equal(function->name, ta_text("main")) &&
        plain_arguments) {
        function->arguments_main = true;
        function->parameter_count = 0;
    }
    function->result_type = ta_annotation(reader, 0, NULL);
    function->infer_result = function->result_type == 0 && !function->generator;
    if (reader->compilation->status != TA_TINYSCRIPT_OK || !ta_expect(reader, "{")) return false;
    function->body = reader->position;
    uint32_t depth = 1;
    while (reader->position < reader->source->count) {
        if (ta_take(reader, "{")) {
            ++depth;
        } else if (ta_take(reader, "}")) {
            if (--depth == 0) {
                function->end = reader->position - 1;
                if (function->result_type == 0) function->result_type = TA_VOID;
                return true;
            }
        } else if (ta_take(reader, "return")) {
            if (function->result_type == 0 && !ta_line_break(reader) &&
                !ta_is(ta_peek(reader), ";") && !ta_is(ta_peek(reader), "}"))
                function->result_type = TA_NUMBER;
        } else {
            ++reader->position;
        }
    }
    return ta_error(reader, "unterminated function body");
}

static bool ta_relative_path(ta_bytes path)
{
    size_t start = 0;
    for (size_t index = 0; index <= path.length; ++index) {
        uint8_t byte = index == path.length ? '/' : path.data[index];
        if (byte == '/') {
            ta_bytes part = {path.data + start, index - start};
            if (part.length == 0 || ta_equal(part, ta_text(".")) || ta_equal(part, ta_text(".."))) return false;
            start = index + 1;
        } else if (byte < 32 || byte == '\\' || byte == ':') return false;
    }
    return true;
}

static uint32_t ta_resolve_source(ta_reader *reader, ta_bytes folder, ta_bytes relative)
{
    ta_compilation *compilation = reader->compilation;
    const ta_tinyscript_compile_request *request = compilation->request;
    if (request->resolve == NULL || !ta_relative_path(relative) ||
        (folder.length != 0 && !ta_relative_path((ta_bytes){folder.data, folder.length - 1}))) return UINT32_MAX;
    ta_token token = ta_peek(reader);
    uint8_t *path = NULL;
    if (compilation->source_count < TA_MAX_FUNCTIONS && folder.length <= SIZE_MAX - relative.length)
        path = ta_allocate(&compilation->arena, folder.length + relative.length, 1);
    if (path == NULL) {
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT,
                (ta_tinyscript_diagnostic){"module workspace exhausted", reader->source_index, token.offset});
        return UINT32_MAX;
    }
    ta_copy(path, folder.data, folder.length);
    ta_copy(path + folder.length, relative.data, relative.length);
    ta_bytes name = {path, folder.length + relative.length};
    ta_bytes text = {0};
    ta_tinyscript_status status = request->resolve(request->resolve_context, name, &text);
    if (status != TA_TINYSCRIPT_OK || (text.length != 0 && text.data == NULL) || text.length > UINT32_MAX) {
        ta_fail(compilation, status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_INVALID : status,
                (ta_tinyscript_diagnostic){"could not resolve imported source", reader->source_index, token.offset});
        return UINT32_MAX;
    }
    uint32_t index = compilation->source_count++;
    compilation->sources[index] = (ta_tinyscript_source){name, text};
    return index;
}

/* This source has a unique address. Only its wrapper can emit the host
 * intrinsic. A user module may freely bind the same spellings. */
static const uint8_t ta_host_source[] =
    "export function request(method:unknown,args:unknown):unknown{return exchange(method,args);}";

static uint32_t ta_import_source(ta_reader *reader)
{
    ta_token path = ta_peek(reader);
    if (path.kind == TA_LITERAL_STRING && path.text.length >= 2 &&
        ta_equal((ta_bytes){path.text.data + 1, path.text.length - 2}, ta_text("tinyscript:host"))) {
        ta_compilation *comp = reader->compilation;
        ++reader->position;
        for (uint32_t i = 0; i < comp->source_count; ++i)
            if (comp->sources[i].text.data == ta_host_source) return i;
        if (comp->source_count == TA_MAX_FUNCTIONS) return UINT32_MAX;
        uint32_t source = comp->source_count++;
        comp->sources[source] = (ta_tinyscript_source){ta_text("tinyscript:host.ts"),
            {ta_host_source, sizeof ta_host_source - 1}};
        return source;
    }
    if (path.kind != TA_LITERAL_STRING || path.text.length < 5 ||
        path.text.data[1] != '.' || path.text.data[2] != '/') return UINT32_MAX;
    ta_bytes relative = {path.text.data + 3, path.text.length - 4};
    const ta_compilation *compilation = reader->compilation;
    ta_bytes caller = compilation->sources[reader->source_index].name;
    size_t parent = caller.length;
    while (parent != 0 && caller.data[parent - 1] != '/')
        --parent;
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        ta_bytes name = compilation->sources[index].name;
        if (name.length >= parent && ta_equal((ta_bytes){name.data, parent}, (ta_bytes){caller.data, parent}) &&
            ta_equal((ta_bytes){name.data + parent, name.length - parent}, relative)) {
            ++reader->position;
            return index;
        }
    }
    uint32_t resolved = ta_resolve_source(reader, (ta_bytes){caller.data, parent}, relative);
    if (resolved != UINT32_MAX) ++reader->position;
    return resolved;
}

static void ta_include_module(ta_program *program, uint32_t source)
{
    if (!program->wanted[source]) {
        program->wanted[source] = true;
        program->modules[program->module_count++] = source;
    }
}

static bool ta_imports(ta_reader *reader, ta_program *program)
{
    uint32_t start = program->import_count;
    if (ta_peek(reader).kind != TA_LITERAL_STRING) {
        if (!ta_expect(reader, "{")) return false;
        while (!ta_take(reader, "}")) {
            if (program->import_count == TA_MAX_FUNCTIONS) return ta_error(reader, "too many imports");
            ta_import *item = &program->imports[program->import_count++];
            item->source = reader->source_index;
            if (!ta_identifier(reader, &item->original)) return false;
            item->name = item->original;
            if (ta_take(reader, "as") && !ta_identifier(reader, &item->name)) return false;
            if (!ta_take(reader, ",")) {
                if (!ta_expect(reader, "}")) return false;
                break;
            }
        }
        if (!ta_expect(reader, "from")) return false;
    }
    uint32_t source = ta_import_source(reader);
    if (source == UINT32_MAX) return ta_error(reader, "import must name a supplied relative JS or TS file");
    ta_include_module(program, source);
    ta_module_plan *plan = &program->plans[reader->source_index];
    ta_dependency *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_dependency));
    if (!edge) return ta_error(reader, "module dependencies exceed workspace");
    *edge = (ta_dependency){.source = source};
    if (plan->last_dependency) plan->last_dependency->next = edge;
    else plan->dependency = edge;
    plan->last_dependency = edge;
    for (uint32_t index = start; index < program->import_count; ++index)
        program->imports[index].target = source;
    return ta_end_statement(reader);
}

static uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name)
{
    for (uint32_t index = 0; index < program->function_count; ++index)
        if (!program->functions[index].script && program->functions[index].source == source && ta_equal(program->functions[index].name, name))
            return index;
    return UINT32_MAX;
}

static bool ta_bigint_token(ta_token token)
{
    return token.kind == TA_LITERAL_NUMBER && token.text.length > 1 &&
        token.text.data[token.text.length - 1] == 'n';
}

static const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name)
{
    for (const ta_module_binding *b = p->bindings; b; b = b->next)
        if (b->source == source && ta_equal(b->name, name)) return b;
    return NULL;
}

static const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name)
{
    if (!p->bindings) return NULL;
    const ta_module_binding *b = ta_own_binding(p, source, name);
    if (b) return b;
    for (uint32_t i = 0; i < p->import_count; ++i) {
        const ta_import *item = &p->imports[i];
        if (item->source == source && ta_equal(item->name, name))
            return ta_own_binding(p, item->target, item->original);
    }
    return NULL;
}

static bool ta_add_module_step(ta_reader *r, ta_program *p, const ta_module_binding *binding,
                               uint32_t begin, uint32_t end)
{
    ta_module_plan *plan = &p->plans[r->source_index];
    ta_module_step *step = ta_allocate(p->scratch, sizeof *step, _Alignof(ta_module_step));
    if (!step) return ta_error(r, "module initialization exceeds workspace");
    *step = (ta_module_step){.binding = binding, .begin = begin, .end = end};
    if (plan->last) plan->last->next = step;
    else plan->first = step;
    plan->last = step;
    return true;
}

/* Keep the grammar's expression span. A graph of primitive constants can
 * live entirely in the image. An observable initializer switches the graph
 * to ordered evaluation, with lexical bindings uninitialized on entry. */
static bool ta_module_declaration(ta_reader *r, ta_program *p, bool writable, bool exported, bool hoisted)
{
    do {
        ta_module_binding *b = ta_allocate(p->scratch, sizeof *b, _Alignof(ta_module_binding));
        if (!b) return ta_error(r, "module bindings exceed workspace");
        *b = (ta_module_binding){.writable = writable, .exported = exported, .source = r->source_index,
            .index = p->binding_count, .hoisted = hoisted};
        uint32_t end_offset = ta_peek(r).declarator_end;
        if (!ta_identifier(r, &b->name)) return false;
        if (ta_own_binding(p, b->source, b->name) || ta_find_function(p, b->source, b->name) != UINT32_MAX)
            return ta_error(r, "duplicate module binding");
        uint8_t annotation = ta_annotation(r, 0, NULL);
        uint8_t kind = TA_VOID;
        if (ta_take(r, "=")) {
            b->begin = r->position;
            while (r->position < r->source->count && ta_peek(r).offset < end_offset) ++r->position;
            b->end = r->position;
            if (b->end <= b->begin) return ta_error(r, "missing module initializer");
            ta_token first = r->source->tokens[b->begin];
            bool negative = b->end - b->begin == 2 && ta_is(first, "-");
            b->literal = negative ? r->source->tokens[b->begin + 1] : first;
            if ((negative || b->end - b->begin == 1) && b->literal.kind == TA_LITERAL_NUMBER && !ta_bigint_token(b->literal)) {
                double n;
                if (!ta_parse_number(b->literal.text, TA_NUMBER_SOURCE, &n)) return ta_error(r, "invalid module number");
                b->bits = (ta_binary64){.number = negative ? -n : n}.bits;
                kind = TA_NUMBER;
            } else if (b->end - b->begin == 1 && first.kind == TA_LITERAL_STRING) kind = TA_STRING;
            else if (b->end - b->begin == 1 && ta_is(first, "null")) kind = TA_NULL;
            else if (b->end - b->begin == 1 && (ta_is(first, "true") || ta_is(first, "false"))) {
                kind = TA_BOOLEAN;
                b->bits = ta_is(first, "true");
            } else { p->evaluate_modules = true; kind = TA_DYNAMIC; }
        } else if (!writable) return ta_error(r, "const requires a module initializer");
        if (annotation && annotation != TA_DYNAMIC && kind != TA_DYNAMIC && annotation != kind)
            return ta_error(r, "module initializer type mismatch");
        b->type = annotation ? annotation : (writable || kind == TA_VOID ? TA_DYNAMIC : kind);
        if (b->type == TA_VOID) b->type = TA_DYNAMIC;
        if (b->type == TA_DYNAMIC && kind != TA_NUMBER) b->bits |= ta_tag_prefix(kind);
        if (p->last_binding) p->last_binding->next = b;
        else p->bindings = b;
        p->last_binding = b;
        ++p->binding_count;
        if ((!hoisted || b->end) && !ta_add_module_step(r, p, b, b->begin, b->end)) return false;
    } while (ta_take(r, ","));
    return ta_end_statement(r);
}

static bool ta_inventory(ta_compilation *compilation, ta_program *program,
                         ta_tinyscript_compiler *scanner)
{
    const ta_tinyscript_compile_request *request = compilation->request;
    bool entry_script = false;
    program->script_entries = request->script_count != 0;
    for (uint32_t i = 0; i < request->script_count; ++i)
        if (request->scripts[i].source == request->entry_source) entry_script = true;
    if (!entry_script) ta_include_module(program, request->entry_source);
    for (uint32_t offset = 0; offset < program->module_count; ++offset) {
        uint32_t index = program->modules[offset];
        if (!ta_scan(scanner, (ta_scan_request){compilation, &program->sources[index], index})) return false;
        ta_reader reader = {compilation, &program->sources[index], index, 0};
        while (reader.position < reader.source->count) {
            if (ta_take(&reader, ";")) continue;
            if (ta_take(&reader, "debugger")) {
                if (!ta_end_statement(&reader)) return false;
                continue;
            }
            if (ta_take(&reader, "import")) {
                if (!ta_imports(&reader, program)) return false;
                continue;
            }
            bool exported = ta_take(&reader, "export");
            if (ta_peek(&reader).kind == TA_OVERLOAD) { ++reader.position; continue; }
            if (ta_peek(&reader).type_fact == TA_TS_DECLARATION) {
                reader.position = ta_token_at_byte(&reader, ta_peek(&reader).type_end);
                continue;
            }
            if (ta_peek(&reader).class_declaration) {
                uint32_t begin = reader.position++;
                ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
                if (!binding) return ta_error(&reader, "class binding exceeds workspace");
                *binding = (ta_module_binding){.writable = true, .exported = exported, .source = index,
                    .index = program->binding_count++, .type = TA_DYNAMIC, .begin = begin};
                if (!ta_identifier(&reader, &binding->name)) return false;
                if (ta_own_binding(program, index, binding->name) || ta_find_function(program, index, binding->name) != UINT32_MAX)
                    return ta_error(&reader, "duplicate module class");
                binding->end = ta_token_at_byte(&reader, reader.source->tokens[begin].class_end);
                if (program->last_binding) program->last_binding->next = binding;
                else program->bindings = binding;
                program->last_binding = binding;
                program->evaluate_modules = true;
                if (!ta_add_module_step(&reader, program, binding, begin, binding->end)) return false;
                reader.position = binding->end;
                continue;
            }
            if (ta_is(ta_peek(&reader), "let") || ta_is(ta_peek(&reader), "var") || ta_is(ta_peek(&reader), "const")) {
                bool hoisted = ta_is(ta_peek(&reader), "var");
                bool writable = !ta_take(&reader, "const");
                if (writable) ++reader.position;
                if (!ta_module_declaration(&reader, program, writable, exported, hoisted)) return false;
                continue;
            }
            uint32_t end_offset = ta_peek(&reader).statement_end;
            if (!exported && end_offset) {
                uint32_t first = reader.position;
                do { ++reader.position; } while (reader.position < reader.source->count && ta_peek(&reader).offset < end_offset);
                program->evaluate_modules = true;
                if (!ta_add_module_step(&reader, program, NULL, first, reader.position)) return false;
                continue;
            }
            if (!ta_expect(&reader, "function")) return false;
            if (program->function_count == TA_MAX_FUNCTIONS) return ta_error(&reader, "too many functions");
            ta_function *function = &program->functions[program->function_count];
            function->source = index;
            function->text_start = reader.source->tokens[reader.position - 1].offset;
            function->exported = exported;
            function->generator = ta_take(&reader, "*");
            if (!ta_signature(&reader, function)) return false;
            function->text_end = reader.source->tokens[function->end].source_end;
            if (ta_equal(function->name, ta_text("console")) ||
                ta_own_binding(program, index, function->name) || ta_find_function(program, index, function->name) != UINT32_MAX)
                return ta_error(&reader, "duplicate function");
            ++program->function_count;
        }
    }
    for (uint32_t index = 0; index < program->import_count; ++index) {
        ta_import item = program->imports[index];
        ta_reader reader = {compilation, &program->sources[item.source], item.source, 0};
        uint32_t function = ta_find_function(program, item.target, item.original);
        const ta_module_binding *b = ta_own_binding(program, item.target, item.original);
        if (!(b && b->exported) && (function == UINT32_MAX || !program->functions[function].exported))
            return ta_error(&reader, "import does not name an exported binding");
        if (ta_own_binding(program, item.source, item.name) || ta_find_function(program, item.source, item.name) != UINT32_MAX)
            return ta_error(&reader, "import shadows a module binding");
        for (uint32_t previous = 0; previous < index; ++previous)
            if (program->imports[previous].source == item.source &&
                ta_equal(program->imports[previous].name, item.name))
                return ta_error(&reader, "duplicate import");
    }
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        ta_reader at = {compilation, &program->sources[unit.source], unit.source, 0};
        if (program->wanted[unit.source]) return ta_error(&at, "source is both a module and a script");
        for (uint32_t j = 0; j < program->function_count; ++j) {
            const ta_function *fn = &program->functions[j];
            if (fn->exported && (fn->script || fn->source == request->entry_source) && ta_equal(fn->name, unit.export_name))
                return ta_error(&at, "duplicate script export");
        }
        if (program->function_count == TA_MAX_FUNCTIONS) return ta_error(&at, "too many script entries");
        program->wanted[unit.source] = true;
        if (!ta_scan(scanner, (ta_scan_request){compilation, &program->sources[unit.source], unit.source})) return false;
        program->functions[program->function_count++] = (ta_function){.source = unit.source, .exported = true,
            .script = true, .name = unit.export_name, .end = at.source->count, .result_type = TA_VOID};
    }
    if (program->evaluate_modules) {
        if (program->function_count == TA_MAX_FUNCTIONS) return false;
        ta_function *start = &program->functions[program->function_count++];
        start->name = ta_text("#module.start");
        start->result_type = TA_VOID;
        program->start_function = program->function_count;
        for (ta_module_binding *b = program->bindings; b; b = b->next) {
            if (b->hoisted) b->type = TA_DYNAMIC; /* A cycle can observe undefined before the initializer. */
            else b->flag = program->binding_count + ++program->flag_count;
        }
    }
    return true;
}

/* Keep the span supplied by tinyparse, including the exact end of a concise
 * arrow body. Nested definitions get table entries and never enter module scope. */
static bool ta_read_lexical(ta_reader *reader, ta_lexical *fn)
{
    ta_token head = ta_peek(reader);
    fn->source.inferred_name = head.inferred_name;
    fn->source.text_start = head.function_start;
    fn->source.text_end = head.function_end;
    if (head.form == TA_FORM_CLASS_CTOR || head.form == TA_FORM_DERIVED_CTOR) {
        ta_reader prefix = *reader;
        prefix.position = 0;
        fn->source.text_end = reader->source->tokens[ta_token_at_byte(&prefix, head.function_start)].class_end;
    }
    fn->arrow = head.form == TA_FORM_ARROW;
    fn->method = head.form == TA_FORM_METHOD || head.form == TA_FORM_CLASS_CTOR || head.form == TA_FORM_DERIVED_CTOR;
    fn->source.callable_kind = head.form == TA_FORM_DERIVED_CTOR ? TA_JS_DERIVED : head.form == TA_FORM_CLASS_CTOR ? TA_JS_CLASS : fn->arrow || head.form == TA_FORM_METHOD ? TA_JS_CALLABLE : TA_JS_CONSTRUCTOR;
    fn->declaration = head.form == TA_FORM_DECLARATION;
    if (ta_is(head, "async") && !ta_is(reader->source->tokens[reader->position + 1], "=>"))
        return ta_error(reader, "async callback requires asynchronous execution");
    if (!fn->arrow && head.form != TA_FORM_METHOD && head.form != TA_FORM_CLASS_CTOR && head.form != TA_FORM_DERIVED_CTOR && !ta_expect(reader, "function")) return false;
    if (!fn->arrow && ta_peek(reader).type_fact != TA_TS_PARAMETERS &&
        !ta_is(ta_peek(reader), "(") && !ta_identifier(reader, &fn->source.name)) return false;
    ta_skip_type_span(reader, TA_TS_PARAMETERS);
    bool grouped = ta_take(reader, "(");
    while (!grouped || !ta_take(reader, ")")) {
        uint32_t i = fn->source.parameter_count;
        if (i == TA_SOURCE_PARAMETERS || !ta_identifier(reader, &fn->source.parameters[i]))
            return ta_error(reader, "unsupported callback parameter list");
        for (uint32_t j = 0; j < i; ++j)
            if (ta_equal(fn->source.parameters[i], fn->source.parameters[j])) return ta_error(reader, "duplicate parameter");
        if (!ta_parameter_type(reader, &fn->source, i, TA_DYNAMIC, NULL)) return false;
        ++fn->source.parameter_count;
        if (!grouped || !ta_take(reader, ",")) {
            if (grouped && !ta_expect(reader, ")")) return false;
            break;
        }
    }
    if (!ta_annotation(reader, TA_DYNAMIC, NULL) || (fn->arrow && !ta_expect(reader, "=>"))) return false;
    fn->expression = !ta_take(reader, "{");
    if (!fn->arrow && fn->expression) return ta_error(reader, "expected function body");
    fn->source.body = reader->position;
    fn->source.source = reader->source_index;
    fn->source.result_type = TA_DYNAMIC;
    uint32_t lo = reader->position, hi = reader->source->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (reader->source->tokens[mid].offset < head.function_end) lo = mid + 1;
        else hi = mid;
    }
    fn->after = lo;
    if (lo < reader->position || (!fn->expression && (lo == 0 || !ta_is(reader->source->tokens[lo - 1], "}"))))
        return ta_error(reader, "invalid function span");
    fn->source.end = fn->expression ? lo : lo - 1;
    return true;
}

static bool ta_class_named_key(ta_token token, const char *name)
{
    if (token.kind != TA_LITERAL_STRING) return ta_is(token, name);
    uint8_t bytes[32];
    ta_buffer units = {bytes, sizeof bytes, 0};
    if (!ta_string_decode(token.text, &units)) return false;
    return ta_equals_ascii((ta_bytes){bytes, units.length}, ta_text(name));
}

/* A field expression runs with the newly constructed receiver. Enter it as
 * a guest closure, just like a method, while scanning computed names in the
 * surrounding class scope. The token before its body owns the nested span. */
static bool ta_inventory_field(ta_reader *r, ta_program *p, uint32_t owner, ta_token *head,
                               uint32_t after, ta_class_field *field)
{
    field->kind = head->class_element_kind;
    field->after = after;
    if (!head->field_value) return true;
    uint32_t start = ta_token_at_byte(r, head->field_value);
    bool block = field->kind == TA_FIELD_BLOCK;
    ta_token *tokens = r->source->tokens;
    uint32_t begin = block ? start + 1 : start;
    uint32_t end = block || ta_is(tokens[after - 1], ";") ? after - 1 : after;
    if (!begin || end < begin || p->definitions + p->closure_count >= TA_MAX_FUNCTIONS)
        return ta_error(r, "class initializer exceeds workspace");
    ta_lexical *fn = ta_allocate(p->scratch, sizeof *fn, _Alignof(ta_lexical));
    if (!fn) return false;
    *fn = (ta_lexical){.owner = owner, .after = after, .expression = !block, .method = true, .initializer = true, .static_block = block,
        .source = {.source = r->source_index, .body = begin, .end = end, .result_type = TA_DYNAMIC,
                   .callable_kind = TA_JS_CALLABLE, .text_start = tokens[start].offset, .text_end = head->class_element_end}};
    uint32_t first = begin, last = end;
    while (first < last && ta_is(tokens[first], "(") && ta_is(tokens[last - 1], ")")) { ++first; --last; }
    if (!block && first < last && tokens[first].class_end && tokens[first].inferred_name == UINT32_MAX &&
        !tokens[first + 1].identifier && ta_token_at_byte(r, tokens[first].class_end) == last) {
        /* SetFunctionName precedes the anonymous class's own static blocks.
         * Supply its evaluated field key as a compiler-private parameter. */
        fn->named_class = tokens[first].offset + 1;
        fn->source.parameter_count = 1;
        fn->source.parameters[0] = ta_text("field.key");
        fn->source.parameter_types[0] = TA_DYNAMIC;
        if (!p->arity) p->arity = 1;
    }
    uint32_t capacity = end - begin;
    if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
    if (capacity && !(fn->captures = ta_allocate(p->scratch, capacity * sizeof(ta_capture), _Alignof(ta_capture)))) return false;
    p->closures[p->closure_count++] = fn;
    field->initializer = p->closure_count;
    tokens[begin - 1].closure = (uint16_t)p->closure_count;
    return true;
}

/* Record the actual constructor before lowering any class elements. The
 * grammar gives every member its own span, even around nested computed keys. */
static bool ta_inventory_class(ta_reader *r, ta_program *p, uint32_t owner)
{
    uint32_t start = r->position, end = ta_token_at_byte(r, ta_peek(r).class_end);
    ta_token *tokens = r->source->tokens, *head = &tokens[start];
    uint32_t name = tokens[start + 1].identifier ? start + 2 : head->inferred_name;
    uint32_t body = ta_token_at_byte(r, head->class_body);
    bool derived = ta_is(tokens[start + 1 + (tokens[start + 1].identifier ? 1u : 0u)], "extends");
    ta_class_field **next = &head->fields;
    uint32_t field_index[2] = {0, 0};
    for (uint32_t i = body + 1; i + 1 < end;) {
        if (ta_is(tokens[i], ";")) { ++i; continue; }
        if (!tokens[i].class_element_end) return ta_error(r, "unsupported class element");
        uint32_t after = ta_token_at_byte(r, tokens[i].class_element_end);
        if (after <= i) return ta_error(r, "invalid class element span");
        if (tokens[i].class_element_kind) {
            ta_class_field *field = ta_allocate(p->scratch, sizeof *field, _Alignof(ta_class_field));
            if (!field) return false;
            *field = (ta_class_field){.index = field_index[tokens[i].class_element_kind != TA_FIELD_INSTANCE]++};
            *next = field;
            next = &field->next;
            tokens[i].fields = field;
            if (!ta_inventory_field(r, p, owner, &tokens[i], after, field)) return false;
            i = after;
            continue;
        }
        bool ctor = ta_class_named_key(tokens[i], "constructor");
        if (ta_is(tokens[i], "static") && ta_class_named_key(tokens[i + 1], "prototype"))
            return ta_error(r, "static class method cannot be named prototype");
        if (ctor && tokens[i + 1].form == TA_FORM_METHOD) {
            if (head->constructor_token) return ta_error(r, "duplicate class constructor");
            head->constructor_token = i + 1;
            tokens[i + 1].form = derived ? TA_FORM_DERIVED_CTOR : TA_FORM_CLASS_CTOR;
            tokens[i + 1].inferred_name = name;
            tokens[i + 1].function_start = head->offset;
        }
        /* The static modifier belongs to the class element; the underlying
         * MethodDefinition starts at its property name. */
        if (ta_is(tokens[i], "static") && i + 1 < after && !ta_is(tokens[i + 1], "(")) {
            for (uint32_t j = i + 1; j < after; ++j) {
                if (tokens[j].form == TA_FORM_METHOD && tokens[j].function_end == tokens[i].class_element_end) {
                    tokens[j].function_start = tokens[i + 1].offset;
                    break;
                }
            }
        }
        i = after;
    }
    if (head->constructor_token) tokens[head->constructor_token].fields = head->fields;
    else {
        if (p->definitions + p->closure_count >= TA_MAX_FUNCTIONS) return ta_error(r, "too many nested functions");
        ta_lexical *fn = ta_allocate(p->scratch, sizeof *fn, _Alignof(ta_lexical));
        if (!fn) return ta_error(r, "default constructor exceeds workspace");
        *fn = (ta_lexical){.owner = owner, .after = end, .fields = head->fields, .implicit_derived = derived, .source = {.source = r->source_index,
            .body = end - 1, .end = end - 1, .text_start = head->offset, .text_end = head->class_end, .result_type = TA_DYNAMIC,
            .callable_kind = derived ? TA_JS_DERIVED : TA_JS_CLASS, .inferred_name = name}};
        if (head->fields) {
            fn->captures = ta_allocate(p->scratch, sizeof(ta_capture), _Alignof(ta_capture));
            if (!fn->captures) return false;
        }
        p->closures[p->closure_count++] = fn;
        head->default_constructor = (uint16_t)p->closure_count;
    }
    return true;
}

static bool ta_inventory_nested(ta_compilation *compilation, ta_program *program, uint32_t owner, const ta_function *fn)
{
    ta_tokens *source = &program->sources[fn->source];
    for (uint32_t i = fn->body; i < fn->end;) {
        ta_token *head = &source->tokens[i++];
        ta_reader reader = {compilation, source, fn->source, i - 1};
        if (head->class_end && !ta_inventory_class(&reader, program, owner)) return false;
        if (!head->form) {
            if (head->closure) i = program->closures[head->closure - 1]->after;
            continue;
        }
        if (program->definitions + program->closure_count >= TA_MAX_FUNCTIONS)
            return ta_error(&reader, "too many nested functions");
        ta_lexical *nested = ta_allocate(program->scratch, sizeof *nested, _Alignof(ta_lexical));
        if (!nested) return false;
        *nested = (ta_lexical){.owner = owner, .fields = head->fields};
        if (!ta_read_lexical(&reader, nested) || nested->after < i || nested->after > fn->end) return false;
        uint32_t capacity = nested->source.end - nested->source.body + (nested->arrow ? 4u : nested->fields ? 1u : 0u);
        if (capacity > TA_MAX_LOCALS) capacity = TA_MAX_LOCALS;
        if (capacity) {
            nested->captures = ta_allocate(program->scratch, capacity * sizeof(ta_capture), _Alignof(ta_capture));
            if (!nested->captures) return false;
        }
        if (nested->source.parameter_count > program->arity) program->arity = nested->source.parameter_count;
        program->closures[program->closure_count++] = nested;
        head->closure = (uint16_t)program->closure_count;
        i = nested->after;
    }
    return true;
}

enum { TA_FRAME_TARGET = 1, TA_FRAME_SUPER_CALL = 2, TA_FRAME_SUPER_PROPERTY = 4 };
static bool ta_uses_frame_binding(const ta_program *, const ta_function *, unsigned);

static bool ta_inventory_closures(ta_compilation *compilation, ta_program *program)
{
    program->definitions = program->function_count;
    for (uint32_t owner = 0; owner < program->definitions + program->closure_count; ++owner) {
        const ta_function *fn = owner < program->definitions ? &program->functions[owner] :
            &program->closures[owner - program->definitions]->source;
        if (owner + 1 == program->start_function) {
            for (uint32_t i = 0; i < program->module_count; ++i) {
                uint32_t index = program->modules[i];
                for (const ta_module_step *step = program->plans[index].first; step; step = step->next) {
                    ta_function fragment = {.source = index, .body = step->begin, .end = step->end};
                    if (!ta_inventory_nested(compilation, program, owner, &fragment)) return false;
                }
            }
        } else if (!ta_inventory_nested(compilation, program, owner, fn)) return false;
    }
    for (uint32_t i = 0; i < program->closure_count; ++i) {
        ta_lexical *fn = program->closures[i];
        fn->home = fn->method && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_PROPERTY);
        if (fn->home && program->arity < 4) program->arity = 4;
    }
    return true;
}

static uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name)
{
    uint32_t index = ta_find_function(program, source, name);
    if (index != UINT32_MAX) return index;
    for (uint32_t item = 0; item < program->import_count; ++item) {
        ta_import imported = program->imports[item];
        if (imported.source == source && ta_equal(imported.name, name))
            return ta_find_function(program, imported.target, imported.original);
    }
    return UINT32_MAX;
}

static ta_binding *ta_local(ta_body *body, ta_bytes name)
{
    uint32_t count = body->binding_count;
    while (count != 0)
        if (ta_equal(body->bindings[--count].name, name)) return &body->bindings[count];
    return NULL;
}

static ta_binding *ta_resolve_value(ta_reader *r, ta_body *body, ta_bytes name, ta_binding *location)
{
    ta_binding *local = ta_local(body, name);
    if (local) return local;
    const ta_module_binding *b = ta_module_name(body->program, r->source_index, name);
    if (!b) return NULL;
    bool imported = b->source != r->source_index || !ta_equal(b->name, name);
    *location = (ta_binding){.name = name, .slot = b->index, .type = b->type,
        .writable = b->writable && !imported, .module = true, .flag = b->flag, .imported = imported};
    return location;
}

static void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index)
{
    ta_write_byte(writer, opcode);
    ta_write_unsigned(writer, index);
}

static void ta_integer(ta_writer *writer, uint32_t number)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, (int32_t)number);
}

static void ta_call_intrinsic(ta_body *body, uint32_t intrinsic)
{
    ta_program *program = body->program;
    if (intrinsic < TA_ALL_INTRINSICS && body->original_intrinsics && !ta_intrinsics[intrinsic].preserves_intrinsics) body->effectful = true;
    if (program->intrinsic_slots[intrinsic] == 0) {
        program->intrinsics[program->intrinsic_count++] = (uint16_t)intrinsic;
        program->intrinsic_slots[intrinsic] = (uint16_t)program->intrinsic_count;
    }
    ta_index_instruction(&body->writer, TA_OP_CALL, program->intrinsic_slots[intrinsic] - 1u);
}

/* WASM numbers imports before definitions. Reserve two LEB bytes for a
 * direct call so discovering a later import never moves instruction spans. */
static void ta_call_definition(ta_body *body, uint32_t function)
{
    /* The kernel proof checks the surviving call list after inlining. */
    ta_call_site *call = ta_allocate(body->program->scratch, sizeof *call, _Alignof(ta_call_site));
    if (call == NULL) {
        body->writer.failed = true;
        return;
    }
    ta_write_byte(&body->writer, TA_OP_CALL);
    ta_buffer *output = body->writer.output;
    *call = (ta_call_site){body->program->calls, output->data + output->length, function};
    body->program->calls = call;
    ta_write_byte(&body->writer, 128);
    ta_write_byte(&body->writer, 0);
}

/* Internal operator marker. WASM has no floating-point remainder instruction. */
enum { TA_INSTANCEOF = 0xf9, TA_ABSTRACT_EQ = 0xfc, TA_ABSTRACT_NE = 0xfd, TA_IN_ARRAY = 0xfe };

static bool ta_binary(ta_token token, ta_operator *operator)
{
    static const struct { const char *text; uint8_t opcode; uint8_t precedence; } choices[] = {
        {"**", TA_NUMERIC_POWER, 11}, {"*", TA_OP_F64_MUL, 10}, {"/", TA_OP_F64_DIV, 10}, {"%", TA_NUMERIC_REMAINDER, 10},
        {"+", TA_OP_F64_ADD, 9}, {"-", TA_OP_F64_SUB, 9},
        {"<", TA_OP_F64_LT, 7}, {"<=", TA_OP_F64_LE, 7},
        {">", TA_OP_F64_GT, 7}, {">=", TA_OP_F64_GE, 7},
        {"in", TA_IN_ARRAY, 7}, {"instanceof", TA_INSTANCEOF, 7}, {"==", TA_ABSTRACT_EQ, 6}, {"!=", TA_ABSTRACT_NE, 6}, {"===", TA_OP_F64_EQ, 6}, {"!==", TA_OP_F64_NE, 6},
        {"&", TA_OP_I32_AND, 5}, {"^", TA_OP_I32_XOR, 4}, {"|", TA_OP_I32_OR, 3},
        {"<<", TA_OP_I32_SHL, 8}, {">>", TA_OP_I32_SHR_S, 8}, {">>>", TA_OP_I32_SHR_U, 8},
    };
    if (ta_is(token, "??")) {
        *operator = (ta_operator){.kind = TA_NULLISH, .precedence = 1};
        return true;
    }
    if (ta_is(token, "&&") || ta_is(token, "||")) {
        bool both = ta_is(token, "&&");
        *operator = (ta_operator){.kind = TA_SHORT_CIRCUIT, .opcode = both ? 0 : 1,
                                  .precedence = both ? 2 : 1};
        return true;
    }
    for (size_t index = 0; index < sizeof choices / sizeof choices[0]; ++index) {
        if (!ta_is(token, choices[index].text)) continue;
        *operator = (ta_operator){.kind = TA_BINARY, .opcode = choices[index].opcode,
                                  .precedence = choices[index].precedence};
        return true;
    }
    return false;
}

static uint8_t ta_bigint_operation_code(ta_body *body, uint8_t opcode)
{
    ta_writer *writer = &body->writer;
    switch (opcode) {
        case TA_OP_F64_ADD: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_ADD); return TA_BIGINT;
        case TA_OP_F64_SUB: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_SUBTRACT); return TA_BIGINT;
        case TA_OP_F64_MUL: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_MULTIPLY); return TA_BIGINT;
        case TA_OP_F64_DIV: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_DIVIDE); return TA_BIGINT;
        case TA_NUMERIC_REMAINDER: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_REMAINDER); return TA_BIGINT;
        case TA_NUMERIC_POWER: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_POWER); return TA_BIGINT;
        case TA_OP_F64_NEG: ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_NEGATE); return TA_BIGINT;
        default: break;
    }
    static const uint8_t comparison[] = {
        TA_OP_I32_EQ, TA_OP_I32_NE, TA_OP_I32_LT_S, TA_OP_I32_GT_S, TA_OP_I32_LE_S, TA_OP_I32_GE_S,
    };
    if (opcode < TA_OP_F64_EQ || opcode > TA_OP_F64_GE) return 0;
    ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_COMPARE);
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, 0);
    ta_write_byte(writer, comparison[opcode - TA_OP_F64_EQ]);
    return TA_BOOLEAN;
}

static void ta_load(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, 0); /* alignment hint */
    ta_write_byte(writer, 0); /* static offset */
}

static void ta_box_value(ta_body *body, uint8_t type)
{
    if (type == TA_DYNAMIC) return;
    if (type == TA_NUMBER) {
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMBER);
        return;
    }
    ta_writer *writer = &body->writer;
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_EXTEND_I32_U);
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(type));
    if (type != TA_VOID) ta_write_byte(writer, TA_OP_I64_OR);
}

/* Move a just-emitted conversion back to its operand, along with any
 * relocations in the code that follows. All existing calls precede end. */
static bool ta_insert_conversion(ta_body *body, size_t position, size_t end)
{
    ta_buffer *code = body->writer.output;
    if (body->writer.failed) return false;
    size_t width = code->length - end;
    uint8_t conversion[16]; /* extend_u, const, signed LEB64, or */
    if (width > sizeof conversion || position > end) return false;
    ta_copy(conversion, code->data + end, width);
    for (size_t i = end; i > position; --i) code->data[i - 1 + width] = code->data[i - 1];
    ta_copy(code->data + position, conversion, width);
    for (ta_call_site *call = body->program->calls; call != NULL && call->operand >= code->data + position;
         call = call->previous) call->operand += width;
    return true;
}

static bool ta_box_prior_arm(ta_body *body, size_t position, uint8_t type)
{
    if (type == TA_DYNAMIC) return true;
    size_t end = body->writer.output->length;
    ta_box_value(body, type);
    return ta_insert_conversion(body, position, end);
}

static bool ta_bitwise_operator(uint8_t opcode)
{
    return opcode >= TA_OP_I32_AND && opcode <= TA_OP_I32_SHR_U;
}

static uint8_t ta_emit_bits(ta_body *body, uint8_t opcode, uint8_t left, uint8_t right, size_t right_start)
{
    bool unary = opcode == TA_BITWISE_NOT;
    if (left == TA_NUMBER && (unary || right == TA_NUMBER)) {
        size_t end = body->writer.output->length;
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
        if (!unary && !ta_insert_conversion(body, right_start, end)) return 0;
        if (unary) ta_integer(&body->writer, UINT32_MAX);
        else ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
        ta_write_byte(&body->writer, unary ? TA_OP_I32_XOR : opcode);
        ta_write_byte(&body->writer, opcode == TA_OP_I32_SHR_U ? TA_OP_F64_CONVERT_I32_U : TA_OP_F64_CONVERT_I32_S);
        return TA_NUMBER;
    }
    if (unary) {
        ta_box_value(body, left);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_BIT_NOT);
    } else {
        if (!ta_box_prior_arm(body, right_start, left)) return 0;
        ta_box_value(body, right);
        ta_integer(&body->writer, opcode);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
    }
    if (left == TA_BIGINT || (!unary && right == TA_BIGINT)) {
        ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        return TA_BIGINT;
    }
    if (left == TA_DYNAMIC || (!unary && right == TA_DYNAMIC)) return TA_DYNAMIC;
    ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
    return TA_NUMBER;
}

static bool ta_truth(ta_reader *reader, ta_body *body, uint8_t input)
{
    switch (input) {
        case TA_DYNAMIC: ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH); return true;
        case TA_FUNCTION: case TA_NATIVE: case TA_RECORD: case TA_NULL: case TA_BOOLEAN: case TA_SYMBOL: case TA_WEAK_REF: case TA_WEAK_SET: case TA_WEAK_MAP: case TA_SET: case TA_MAP: case TA_ARRAY: case TA_ITERATOR: return true; /* Collection handles are nonzero. */
        case TA_STRING:
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
            return true;
        case TA_VOID:
            ta_write_byte(&body->writer, TA_OP_I32_CONST);
            ta_write_signed(&body->writer, 0);
            return true;
        case TA_BIGINT:
            ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_NONZERO);
            return true;
        case TA_NUMBER:
            /* abs(x) > 0 handles NaN and both signed zeros with one evaluation. */
            ta_write_byte(&body->writer, TA_OP_F64_ABS);
            ta_write_byte(&body->writer, TA_OP_F64_CONST);
            ta_write_double(&body->writer, 0);
            ta_write_byte(&body->writer, TA_OP_F64_GT);
            return true;
        default: return ta_error(reader, "unsupported condition type");
    }
}

static void ta_logical_left(ta_body *body, const ta_operator *operator)
{
    uint8_t type = operator->value_type;
    if (type == TA_VOID) return;
    if (type == TA_BOOLEAN || type == TA_NULL) {
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, type == TA_NULL || operator->opcode == 0 ? 0 : 1);
    } else ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, operator->saved_slot);
}

static uint32_t ta_scratch_slot(ta_body *body, uint8_t type)
{
    uint32_t *saved = &body->temporary_slots[type == TA_DYNAMIC ? 3 : type == TA_STRING ? 2 : type == TA_NUMBER ? 0 : 1];
    if (*saved == 0) {
        ta_function *function = body->function;
        uint32_t next = function->parameter_count + function->local_count;
        if (next >= TA_MAX_LOCALS) return UINT32_MAX;
        function->local_types[function->local_count++] = type;
        *saved = next + 1;
    }
    return *saved - 1;
}

static bool ta_start_logical(ta_reader *reader, ta_body *body, ta_operator *operator)
{
    uint8_t type = operator->value_type;
    if (type == TA_SYMBOL || type == TA_BIGINT || type == TA_NUMBER || type == TA_STRING || ta_object_type(type) || type == TA_DYNAMIC) {
        operator->saved_slot = ta_scratch_slot(body, type);
        if (operator->saved_slot == UINT32_MAX) return ta_error(reader, "expression exceeds local limit");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, operator->saved_slot);
    }
    if (!ta_truth(reader, body, type)) return false;
    ++body->labels;
    ta_write_byte(&body->writer, TA_OP_IF);
    operator->code_start = body->writer.output->length;
    ta_write_byte(&body->writer, ta_wasm_type(type));
    if (operator->opcode != 0) {
        ta_logical_left(body, operator);
        operator->branch_end = body->writer.output->length;
        ta_write_byte(&body->writer, TA_OP_ELSE);
    }
    return true;
}

static ta_emission_mark ta_mark_emission(const ta_body *body)
{
    const ta_program *program = body->program;
    ta_emission_mark mark = {
        .arena_used = program->scratch->used, .code_length = program->code.length, .data_length = program->data.length,
        .calls = program->calls, .intrinsic_count = program->intrinsic_count, .layouts = program->layouts,
        .argument_slot_count = body->argument_slot_count,
        .local_count = body->function->local_count,
        .temporary_slots = {body->temporary_slots[0], body->temporary_slots[1], body->temporary_slots[2], body->temporary_slots[3]},
        .input_memory = program->input_memory, .export_memory = program->export_memory,
    };
    ta_copy(mark.addressed, program->addressed, sizeof mark.addressed);
    return mark;
}

/* Keep the tagged value in a reusable local while testing both nullish
 * tags. A taken arm restores it before any guest expressions can run. */
static bool ta_nullish_condition(ta_reader *reader, ta_body *body, uint32_t *saved)
{
    *saved = ta_scratch_slot(body, TA_DYNAMIC);
    if (*saved == UINT32_MAX) return ta_error(reader, "nullish check exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, *saved);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, *saved);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NULL));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_I32_OR);
    return true;
}

static bool ta_start_nullish(ta_reader *reader, ta_body *body, ta_operator *operator)
{
    if (operator->value_type == TA_DYNAMIC) {
        operator->code_start = body->writer.output->length;
        if (!ta_nullish_condition(reader, body, &operator->saved_slot)) return false;
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_write_byte(&body->writer, TA_I64);
        operator->branch_end = body->writer.output->length;
        ++body->labels;
        return true;
    }
    if (operator->value_type == TA_VOID) return true;
    if (operator->value_type == TA_NULL) {
        ta_write_byte(&body->writer, TA_OP_DROP);
        return true;
    }
    ta_program *program = body->program;
    size_t used = program->scratch->used;
    ta_emission_mark *mark = ta_allocate(program->scratch, sizeof *mark, _Alignof(ta_emission_mark));
    if (mark == NULL) return ta_error(reader, "fallback exceeds compilation workspace");
    *mark = ta_mark_emission(body);
    mark->arena_used = used;
    operator->fallback = mark;
    return true;
}

static void ta_restore_emission(ta_body *body, const ta_emission_mark *mark)
{
    ta_program *program = body->program;
    while (program->intrinsic_count > mark->intrinsic_count) {
        uint16_t intrinsic = program->intrinsics[--program->intrinsic_count];
        program->intrinsic_slots[intrinsic] = 0;
    }
    program->code.length = mark->code_length;
    if (program->data.length != mark->data_length) {
        for (size_t i = 0; i < 256; ++i)
            if (program->literal_offsets[i] > mark->data_length) program->literal_offsets[i] = 0;
        program->data.length = mark->data_length;
    }
    program->calls = mark->calls;
    ta_copy(program->addressed, mark->addressed, sizeof mark->addressed);
    program->input_memory = mark->input_memory;
    program->export_memory = mark->export_memory;
    body->function->local_count = mark->local_count;
    ta_copy(body->temporary_slots, mark->temporary_slots, sizeof body->temporary_slots);
    body->argument_slot_count = mark->argument_slot_count;
    while (program->layouts != mark->layouts) {
        const ta_image_layout *retired = program->layouts;
        program->layout_buckets[retired->hash % 64] = retired->bucket_next;
        program->layouts = retired->previous;
    }
    program->scratch->used = mark->arena_used;
}

static void ta_emit_type_name(ta_writer *writer, unsigned name)
{
    ta_write_byte(writer, TA_OP_I32_CONST);
    ta_write_signed(writer, TA_NAME_REFERENCE + (int32_t)name);
}

static bool ta_argument_locals(ta_reader *reader, ta_body *body, uint32_t count);

/* The hook is ordinary guest code: reentry, exceptions, and suspension
 * occur in a real WASM frame. Evaluate both operands and read the hook once. */
static bool ta_emit_instanceof(ta_reader *reader, ta_body *body)
{
    if (!ta_argument_locals(reader, body, 3)) return false;
    const uint8_t *slots = body->argument_slots;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_call_intrinsic(body, TA_INTRINSIC_INSTANCE_METHOD);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, slots[2]);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_VOID));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_BOOLEAN);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_call_intrinsic(body, TA_INTRINSIC_ORDINARY_INSTANCE);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    for (uint32_t i = 1; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, 1);
    ta_call_definition(body, TA_MAX_FUNCTIONS);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
    ta_write_byte(&body->writer, TA_OP_END);
    return !body->writer.failed;
}

static bool ta_throw_error(ta_reader *, ta_body *, uint32_t, ta_bytes);
static void ta_empty_block(ta_writer *, uint8_t);

/* Use the original Reflect method identity. Guest getters/setters therefore
 * use ordinary suspendable guest frames and receive the actual this value. */
static bool ta_super_reflect(ta_reader *r, ta_body *body, bool write, bool keep_reference)
{
    uint32_t count = write ? 4u : 3u;
    if (!ta_argument_locals(r, body, count)) return false;
    const uint8_t *slots = body->argument_slots;
    for (uint32_t i = count; i; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    if (keep_reference) for (uint32_t i = 0; i < 3; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[i]);
    if (write) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_box_value(body, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(TA_NATIVE) | (write ? TA_NATIVE_STATIC_REFLECT_SET : TA_NATIVE_STATIC_REFLECT_GET));
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    if (write) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    for (uint32_t i = count; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, count);
    ta_call_definition(body, TA_MAX_FUNCTIONS);
    if (write) {
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        ta_empty_block(&body->writer, TA_OP_IF);
        if (!ta_throw_error(r, body, TA_ERROR_TYPEERROR, ta_text("Cannot assign super property"))) return false;
        ta_write_byte(&body->writer, TA_OP_END);
    }
    return true;
}

/* Both operands are tagged, in source order. The result remains tagged for
 * the assignment expression and for the write that consumes it. */
static void ta_compound_value(ta_body *body, uint8_t opcode)
{
    if (opcode == TA_OP_F64_ADD) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ADD);
    else {
        ta_integer(&body->writer, opcode);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
    }
}

static bool ta_reduce(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_operator operator = expression->operators[--expression->count];
    if (operator.kind == TA_DELETE_EXPRESSION) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "expected delete operand");
        if (!operator.function) { /* GetValue completed on a non-reference. */
            if (expression->types[operator.base] != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            ta_integer(&body->writer, 1);
        }
        expression->types[operator.base] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_ARRAY_WRITE) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "expected array assignment value");
        if (operator.function == TA_INTRINSIC_ARRAY_SET_LENGTH) {
            if (expression->types[operator.base] != TA_NUMBER) return ta_error(reader, "expected numeric array length");
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_SET_LENGTH);
            return true;
        }
        ta_box_value(body, expression->types[operator.base]);
        if (operator.opcode) ta_compound_value(body, operator.opcode);
        if (operator.has_object) {
            if (!ta_super_reflect(reader, body, true, false)) return false;
        } else ta_call_intrinsic(body, operator.function);
        expression->types[operator.base] = TA_DYNAMIC;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_INSTANCEOF) {
        if (expression->depth < 2) return ta_error(reader, "missing instanceof operand");
        uint8_t right = expression->types[--expression->depth];
        if (!ta_box_prior_arm(body, operator.code_start, expression->types[expression->depth - 1]))
            return ta_error(reader, "instanceof exceeds compiler workspace");
        ta_box_value(body, right);
        if (!ta_emit_instanceof(reader, body)) return false;
        expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_IN_ARRAY) {
        if (expression->depth < 2) return ta_error(reader, "missing property key or receiver");
        uint8_t receiver = expression->types[expression->depth - 1];
        uint8_t key = expression->types[expression->depth - 2];
        if (receiver == TA_ARRAY && key == TA_NUMBER) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_HAS);
        else {
            if (!ta_box_prior_arm(body, operator.code_start, key)) return ta_error(reader, "property test exceeds workspace");
            ta_box_value(body, receiver);
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_HAS);
        }
        --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_NULLISH) {
        if (expression->depth != operator.base + 1) return ta_error(reader, "missing nullish fallback");
        if (body->writer.failed) return ta_error(reader, "expression exceeds compilation workspace");
        if (operator.value_type == TA_DYNAMIC) {
            /* A literal fallback has no effects to guard. Encode the tagged
             * constant directly and select between the two value words. */
            ta_buffer *code = body->writer.output;
            if (expression->types[operator.base] == TA_NUMBER && code->length - operator.branch_end == 9 &&
                code->data[operator.branch_end] == TA_OP_F64_CONST) {
                uint64_t bits = 0;
                for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)code->data[operator.branch_end + 1 + i] << (8 * i);
                double number = (ta_binary64){.bits = bits}.number;
                if (number != number) bits = (ta_binary64){.number = ta_binary64_nan()}.bits;
                code->length = operator.code_start;
                ta_write_byte(&body->writer, TA_OP_I64_CONST);
                ta_write_signed64(&body->writer, bits);
                ta_call_intrinsic(body, TA_INTRINSIC_VALUE_DEFAULT);
                --body->labels;
                expression->types[operator.base] = TA_DYNAMIC;
                return true;
            }
            ta_box_value(body, expression->types[operator.base]);
            ta_write_byte(&body->writer, TA_OP_ELSE);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, operator.saved_slot);
            ta_write_byte(&body->writer, TA_OP_END);
            --body->labels;
            expression->types[operator.base] = TA_DYNAMIC;
        } else if (operator.fallback != NULL) {
            ta_restore_emission(body, operator.fallback);
            expression->types[operator.base] = operator.value_type;
        }
        return true;
    }
    if (operator.kind == TA_ALTERNATE) {
        if (expression->depth != operator.base + 1 || body->writer.failed) return ta_error(reader, "invalid conditional");
        uint8_t right = expression->types[operator.base];
        if (right != operator.value_type) {
            if (!ta_box_prior_arm(body, operator.branch_end, operator.value_type)) return ta_error(reader, "conditional exceeds workspace");
            body->writer.output->data[operator.code_start] = TA_I64;
            ta_box_value(body, right);
            expression->types[operator.base] = TA_DYNAMIC;
        }
        ta_write_byte(&body->writer, TA_OP_END);
        --body->labels;
        return true;
    }
    if (operator.kind == TA_SHORT_CIRCUIT) {
        if (expression->depth < 2 || body->writer.failed) return ta_error(reader, "missing logical operand");
        uint8_t right = expression->types[--expression->depth];
        bool widen = right != operator.value_type;
        if (widen) {
            if (operator.opcode != 0 && !ta_box_prior_arm(body, operator.branch_end, operator.value_type))
                return ta_error(reader, "logical expression exceeds workspace");
            body->writer.output->data[operator.code_start] = TA_I64;
            ta_box_value(body, right);
            expression->types[expression->depth - 1] = TA_DYNAMIC;
        }
        if (operator.opcode == 0) {
            ta_write_byte(&body->writer, TA_OP_ELSE);
            ta_logical_left(body, &operator);
            if (widen) ta_box_value(body, operator.value_type);
        }
        ta_write_byte(&body->writer, TA_OP_END);
        --body->labels;
        return true;
    }
    uint32_t operands = operator.kind == TA_BINARY ? 2 : 1;
    uint8_t input = TA_NUMBER;
    if (expression->depth < operands) return ta_error(reader, "missing operand");
    if ((operator.kind == TA_BINARY && ta_bitwise_operator(operator.opcode)) ||
        (operator.kind == TA_UNARY && operator.opcode == TA_BITWISE_NOT)) {
        uint8_t *left = &expression->types[expression->depth - operands];
        uint8_t result = ta_emit_bits(body, operator.opcode, *left, expression->types[expression->depth - 1], operator.code_start);
        if (!result) return ta_error(reader, "bitwise expression exceeds workspace");
        *left = result;
        expression->depth -= operands - 1;
        return true;
    }
    if (operator.kind == TA_TYPEOF) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (*top == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TYPEOF);
        else {
            unsigned name = ta_type_name(*top);
            if (name == TA_NAME_COUNT) return ta_error(reader, "unsupported typeof operand");
            if (*top != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            ta_emit_type_name(&body->writer, name);
        }
        *top = TA_STRING;
        return true;
    }
    if (operator.kind == TA_VOID_EXPRESSION || operator.kind == TA_NUMERIC_PLUS) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (operator.kind == TA_VOID_EXPRESSION) {
            if (*top != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
            *top = TA_VOID;
        } else {
            if (*top == TA_ARRAY || *top == TA_RECORD || *top == TA_SYMBOL || *top == TA_BIGINT) { ta_box_value(body, *top); *top = TA_DYNAMIC; }
            if (*top == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
            if (*top == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
            if (*top == TA_BOOLEAN || *top == TA_NULL) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
            if (*top == TA_VOID || ta_object_type(*top)) {
                if (ta_object_type(*top)) ta_write_byte(&body->writer, TA_OP_DROP);
                ta_write_byte(&body->writer, TA_OP_F64_CONST);
                ta_write_double(&body->writer, ta_binary64_nan());
            }
            *top = TA_NUMBER;
        }
        return true;
    }
    if (operator.kind == TA_UNARY && operator.opcode == TA_OP_I32_EQZ) {
        if (!ta_truth(reader, body, expression->types[expression->depth - 1])) return false;
        ta_write_byte(&body->writer, TA_OP_I32_EQZ);
        expression->types[expression->depth - 1] = TA_BOOLEAN;
        return true;
    }
    if (operator.kind == TA_BINARY && operator.opcode == TA_OP_F64_ADD) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left == TA_STRING && right == TA_STRING) {
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
            --expression->depth;
            return true;
        }
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "addition exceeds workspace");
            ta_box_value(body, right);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ADD);
            uint8_t result = TA_DYNAMIC;
            if (left == TA_STRING || right == TA_STRING || (ta_object_type(left) && left != TA_RECORD) || (ta_object_type(right) && right != TA_RECORD)) {
                ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
                result = TA_STRING;
            } else if (left != TA_DYNAMIC && right != TA_DYNAMIC && left != TA_RECORD && right != TA_RECORD) {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                result = TA_NUMBER;
            }
            --expression->depth;
            expression->types[expression->depth - 1] = result;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_ABSTRACT_EQ || operator.opcode == TA_ABSTRACT_NE)) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || left == TA_DYNAMIC) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_LOOSE_EQUAL);
            if (operator.opcode == TA_ABSTRACT_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
        /* Equal known types use the same operation as strict equality. */
        operator.opcode = operator.opcode == TA_ABSTRACT_EQ ? TA_OP_F64_EQ : TA_OP_F64_NE;
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_OP_F64_EQ || operator.opcode == TA_OP_F64_NE)) {
        uint8_t left = expression->types[expression->depth - 2];
        uint8_t right = expression->types[expression->depth - 1];
        /* Non-number tags occupy NaN encodings. WASM numeric equality
         * therefore implements strict equality directly when either side
         * is known to be a Number, including NaN and signed zero. */
        if ((left == TA_DYNAMIC && right == TA_NUMBER) || (left == TA_NUMBER && right == TA_DYNAMIC)) {
            size_t end = body->writer.output->length;
            ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
            if (left == TA_DYNAMIC && !ta_insert_conversion(body, operator.code_start, end))
                return ta_error(reader, "comparison exceeds workspace");
            ta_write_byte(&body->writer, operator.opcode);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
        if (left == TA_DYNAMIC || right == TA_DYNAMIC) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            /* A known identity or singleton can only match its exact packed
             * value. Strings and BigInts can have equal contents at two handles. */
            uint8_t known = left == TA_DYNAMIC ? right : left;
            if (known == TA_VOID || known == TA_NULL || known == TA_BOOLEAN || known == TA_SYMBOL || ta_object_type(known))
                ta_write_byte(&body->writer, TA_OP_I64_EQ);
            else ta_call_intrinsic(body, TA_INTRINSIC_VALUE_EQUAL);
            if (operator.opcode == TA_OP_F64_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
        if (left == TA_STRING && right == TA_STRING) {
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_EQUAL);
            if (operator.opcode == TA_OP_F64_NE) ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
        if (left != right || left == TA_SYMBOL || left == TA_BOOLEAN || left == TA_NULL || ta_object_type(left) || left == TA_VOID) {
            bool equal = operator.opcode == TA_OP_F64_EQ;
            if (left != right || left == TA_VOID) {
                if (right != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
                if (left != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
                ta_write_byte(&body->writer, TA_OP_I32_CONST);
                ta_write_signed(&body->writer, (left == right) == equal);
            } else {
                ta_write_byte(&body->writer, equal ? TA_OP_I32_EQ : TA_OP_I32_NE);
            }
            --expression->depth;
            expression->types[expression->depth - 1] = TA_BOOLEAN;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && operator.opcode >= TA_OP_F64_LT && operator.opcode <= TA_OP_F64_GE) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "comparison exceeds workspace");
            ta_box_value(body, right);
            ta_integer(&body->writer, operator.opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_RELATIONAL);
            expression->types[expression->depth - 2] = TA_BOOLEAN;
            --expression->depth;
            return true;
        }
    }
    if (operator.kind == TA_BINARY && (operator.opcode == TA_NUMERIC_REMAINDER || operator.opcode == TA_NUMERIC_POWER ||
        (operator.opcode >= TA_OP_F64_SUB && operator.opcode <= TA_OP_F64_DIV))) {
        uint8_t left = expression->types[expression->depth - 2], right = expression->types[expression->depth - 1];
        if (left != right || (left != TA_NUMBER && left != TA_BIGINT)) {
            if (!ta_box_prior_arm(body, operator.code_start, left)) return ta_error(reader, "arithmetic exceeds workspace");
            ta_box_value(body, right);
            ta_integer(&body->writer, operator.opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_ARITHMETIC);
            uint8_t result = TA_DYNAMIC;
            if (left != TA_DYNAMIC && right != TA_DYNAMIC && left != TA_RECORD && right != TA_RECORD) {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                result = TA_NUMBER;
            }
            expression->types[expression->depth - 2] = result;
            --expression->depth;
            return true;
        }
    }
    if (operator.kind == TA_UNARY && operator.opcode == TA_OP_F64_NEG) {
        uint8_t *top = &expression->types[expression->depth - 1];
        if (*top != TA_NUMBER && *top != TA_BIGINT) {
            ta_box_value(body, *top);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NEGATE);
            if (*top == TA_DYNAMIC || *top == TA_RECORD) *top = TA_DYNAMIC;
            else {
                ta_write_byte(&body->writer, TA_OP_F64_REINTERPRET_I64);
                *top = TA_NUMBER;
            }
            return true;
        }
    }
    if ((operator.kind == TA_UNARY || operator.kind == TA_BINARY) &&
        expression->types[expression->depth - 1] == TA_BIGINT) {
        uint32_t first = expression->depth - operands;
        if (expression->types[first] != TA_BIGINT)
            return ta_error(reader, "mixed BigInt and Number operands are outside the current profile");
        uint8_t result = ta_bigint_operation_code(body, operator.opcode);
        if (result == 0) return ta_error(reader, "BigInt operator is not implemented");
        expression->depth = first;
        expression->types[expression->depth++] = result;
        return true;
    }
    bool tagged_yield = operator.kind == TA_YIELD_EXPRESSION && expression->types[expression->depth - 1] != TA_NUMBER;
    if (tagged_yield) ta_box_value(body, expression->types[expression->depth - 1]);
    for (uint32_t index = 0; index < operands; ++index)
        if (expression->types[--expression->depth] != input && !tagged_yield)
            return ta_error(reader, "operand types are outside the scalar profile");
    bool comparison = operator.opcode >= TA_OP_F64_EQ && operator.opcode <= TA_OP_F64_GE;
    expression->types[expression->depth++] = comparison ? TA_BOOLEAN : TA_NUMBER;
    if (operator.kind == TA_YIELD_EXPRESSION) {
        ta_cleanup *cleanup = body->cleanup;
        if (cleanup == NULL) {
            ta_call_intrinsic(body, tagged_yield ? TA_INTRINSIC_YIELD_VALUE : TA_INTRINSIC_YIELD_NUMBER);
        } else {
            /* NEXT carries the resume value out of the expression block.
             * Only a return or throw needs a pending record for cleanup. */
            ta_call_intrinsic(body, tagged_yield ? TA_INTRINSIC_YIELD_GUARDED_VALUE : TA_INTRINSIC_YIELD_GUARDED);
            ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
            ta_write_byte(&body->writer, TA_OP_I32_EQZ);
            ta_index_instruction(&body->writer, TA_OP_BR_IF, 0);
            ta_call_intrinsic(body, TA_INTRINSIC_RESUME_KIND);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->kind);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->value);
            ta_index_instruction(&body->writer, TA_OP_BR, body->labels - cleanup->label);
            ta_write_byte(&body->writer, TA_OP_END);
            --body->labels;
        }
    } else if (operator.opcode == TA_NUMERIC_REMAINDER) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_REMAINDER);
    else if (operator.opcode == TA_NUMERIC_POWER) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_POWER);
    else ta_write_byte(&body->writer, operator.opcode);
    return true;
}

static bool ta_flush(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    while (expression->count != 0 &&
           expression->operators[expression->count - 1].kind >= TA_UNARY)
        if (!ta_reduce(reader, body, expression)) return false;
    return true;
}

static void ta_number_constant(ta_writer *writer, double value)
{
    ta_write_byte(writer, TA_OP_F64_CONST);
    ta_write_double(writer, value);
}

static bool ta_number_member(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (!ta_expect(reader, ".")) return false;
    ta_token name = ta_peek(reader);
    ++reader->position;
    if (ta_is(name, "prototype")) {
        ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_PROTOTYPE);
        expression->types[expression->depth++] = TA_RECORD;
        expression->wants_operand = false;
        return true;
    }
    for (uint32_t i = 0; i < sizeof ta_number_predicates / sizeof ta_number_predicates[0]; ++i) {
        if (!ta_is(name, ta_number_predicates[i])) continue;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_NUMBER_CALL, .base = expression->depth, .function = i};
        return true;
    }
    for (uint32_t i = 0; i < sizeof ta_number_constants / sizeof ta_number_constants[0]; ++i) {
        if (!ta_is(name, ta_number_constants[i].name)) continue;
        ta_number_constant(&body->writer, (ta_binary64){.bits = ta_number_constants[i].bits}.number);
        expression->types[expression->depth++] = TA_NUMBER;
        expression->wants_operand = false;
        return true;
    }
    return ta_error(reader, "unsupported Number member");
}

static bool ta_emit_string(ta_reader *, ta_body *, ta_token);

static void ta_emit_box_object(ta_body *body, uint8_t input, uint8_t mode)
{
    if (!input && mode == TA_BOX_NEW_NUMBER) {
        ta_number_constant(&body->writer, 0);
        input = TA_NUMBER;
    }
    if (!input && mode == TA_BOX_NEW_STRING) {
        ta_integer(&body->writer, (uint32_t)INT32_MIN);
        input = TA_STRING;
    }
    ta_box_value(body, input ? input : TA_VOID);
    ta_integer(&body->writer, mode);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_BOX);
}

static bool ta_object_conversion(ta_reader *reader, ta_body *body, ta_expression *expr, uint8_t mode)
{
    if (ta_take(reader, "(")) {
        expr->operators[expr->count++] = (ta_operator){.kind = TA_CONVERSION_CALL, .base = expr->depth,
            .function = TA_DYNAMIC, .opcode = mode};
    } else {
        ta_emit_box_object(body, 0, mode);
        expr->types[expr->depth++] = TA_DYNAMIC;
        expr->wants_operand = false;
    }
    return true;
}

static bool ta_pending_construct(const ta_expression *expr)
{
    return expr->count && expr->operators[expr->count - 1].kind == TA_NEW_TARGET;
}

static bool ta_read_builtin(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_token builtin = ta_peek(reader);
    if (reader->position + 2 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ".")) {
        ta_token member = reader->source->tokens[reader->position + 2];
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
            if (!ta_is(builtin, ta_static_functions[i].owner) || !ta_is(member, ta_static_functions[i].member)) continue;
            if (ta_static_functions[i].direct_lowering && !ta_pending_construct(expression) && reader->position + 3 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 3], "(")) break;
            ta_token path = {.kind = TA_WORD, .text = ta_text(ta_static_functions[i].path)};
            if (!ta_emit_string(reader, body, path)) return false;
            ta_call_intrinsic(body, TA_INTRINSIC_BUILTIN_FUNCTION);
            reader->position += 3;
            expression->types[expression->depth++] = TA_DYNAMIC;
            expression->wants_operand = false;
            return true;
        }
    }
    if (ta_take(reader, "JSON")) {
        if (!ta_expect(reader, ".")) return false;
        bool stringify = ta_take(reader, "stringify");
        if ((!stringify && !ta_expect(reader, "parse")) || !ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_OBJECT_CALL, .base = expression->depth, .function = stringify ? TA_INTRINSIC_JSON_STRINGIFY : TA_INTRINSIC_JSON_PARSE, .opcode = stringify ? 3 : 2,
            .value_type = TA_DYNAMIC};
        return true;
    }
    bool reflect = ta_take(reader, "Reflect");
    if (reflect || ta_take(reader, "Object")) {
        if (!reflect && ta_is(ta_peek(reader), "(")) return ta_object_conversion(reader, body, expression, TA_BOX_TO_OBJECT);
        if (!ta_expect(reader, ".")) return false;
        if (!reflect && ta_take(reader, "prototype")) {
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_ROOT);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        uint8_t method, arity = 2, result = TA_DYNAMIC;
        if (reflect && (ta_is(ta_peek(reader), "apply") || ta_is(ta_peek(reader), "construct"))) {
            bool construct = ta_take(reader, "construct");
            if (!construct) ++reader->position;
            if (!ta_expect(reader, "(")) return false;
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_APPLY_CALL, .base = expression->depth, .opcode = 3, .function = construct, .value_type = TA_DYNAMIC};
            return true;
        }
        if (reflect) {
            if (!ta_expect(reader, "ownKeys")) return false;
            method = TA_INTRINSIC_REFLECT_KEYS; arity = 1; result = TA_ARRAY;
        } else if (ta_take(reader, "keys")) { method = TA_INTRINSIC_OBJECT_KEYS; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "values")) { method = TA_INTRINSIC_OBJECT_VALUES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "entries")) { method = TA_INTRINSIC_OBJECT_ENTRIES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "getOwnPropertyNames")) { method = TA_INTRINSIC_OBJECT_NAMES; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "getOwnPropertySymbols")) { method = TA_INTRINSIC_OBJECT_SYMBOLS; arity = 1; result = TA_ARRAY; }
        else if (ta_take(reader, "create")) { method = TA_INTRINSIC_OBJECT_CREATE; result = TA_RECORD; }
        else if (ta_take(reader, "getPrototypeOf")) { method = TA_INTRINSIC_OBJECT_PROTOTYPE; arity = 1; }
        else if (ta_take(reader, "setPrototypeOf")) method = TA_INTRINSIC_OBJECT_SET_PROTOTYPE;
        else return ta_error(reader, "unsupported Object member");
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_OBJECT_CALL, .base = expression->depth, .function = method, .opcode = arity, .value_type = result};
        return true;
    }
    if (ta_is(builtin, "Number") || ta_is(builtin, "BigInt") || ta_is(builtin, "Boolean") || ta_is(builtin, "String")) {
        ++reader->position;
        if (ta_is(builtin, "String") && ta_take(reader, ".")) {
            if (!ta_expect(reader, "prototype")) return false;
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_PROTOTYPE);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        if (ta_is(builtin, "Number") && ta_is(ta_peek(reader), ".")) return ta_number_member(reader, body, expression);
        if (ta_is(builtin, "BigInt") && ta_take(reader, ".")) {
            if (ta_take(reader, "prototype")) {
                ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_PROTOTYPE);
                expression->types[expression->depth++] = TA_RECORD;
                expression->wants_operand = false;
                return true;
            }
            uint8_t method = TA_INTRINSIC_BIGINT_AS_INT_N;
            if (ta_take(reader, "asUintN")) method = TA_INTRINSIC_BIGINT_AS_UINT_N;
            else if (!ta_expect(reader, "asIntN")) return false;
            if (!ta_expect(reader, "(")) return false;
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_OBJECT_CALL, .base = expression->depth, .function = method, .opcode = 2, .value_type = TA_BIGINT};
            return true;
        }
        if (!ta_expect(reader, "(")) return false;
        uint8_t target = ta_is(builtin, "Number") ? TA_NUMBER : ta_is(builtin, "Boolean") ? TA_BOOLEAN : ta_is(builtin, "String") ? TA_STRING : TA_BIGINT;
        ta_token literal = ta_peek(reader);
        if (target == TA_NUMBER && literal.kind == TA_LITERAL_STRING &&
            reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ")")) {
            ta_buffer data = body->program->data;
            size_t start = data.length;
            if (!ta_string_decode(literal.text, &data)) return ta_error(reader, "invalid string or literal workspace exhausted");
            ta_bytes units = {data.data + start, data.length - start};
            double value;
            if (!ta_parse_number(units, TA_NUMBER_STRING, &value)) value = ta_binary64_nan();
            ta_number_constant(&body->writer, value);
            reader->position += 2;
            expression->types[expression->depth++] = TA_NUMBER;
            expression->wants_operand = false;
            return true;
        }
        expression->operators[expression->count++] = (ta_operator){
            .kind = TA_CONVERSION_CALL, .base = expression->depth, .function = target};
        return true;
    }
    if (!ta_expect(reader, "Date") || !ta_expect(reader, ".") || !ta_expect(reader, "now") ||
        !ta_expect(reader, "(") || !ta_expect(reader, ")")) return false;
    ta_call_intrinsic(body, TA_INTRINSIC_CLOCK_NOW);
    expression->types[expression->depth++] = TA_NUMBER;
    expression->wants_operand = false;
    return true;
}

/* The same lowering handles an eager immutable operand and a reference
 * converted after all argument expressions have run. Word methods consume
 * ToUint32 operands and apply the operation once the last word is present. */
static void ta_lower_math_operand(ta_body *body, uint8_t kind, uint8_t opcode, bool prior)
{
    if (kind == TA_MATH_WORD) ta_call_intrinsic(body, TA_INTRINSIC_NUMBER_INT32);
    else if (kind == TA_MATH_UNARY || prior) {
        ta_write_byte(&body->writer, opcode);
        if (opcode == TA_OP_F32_DEMOTE_F64) ta_write_byte(&body->writer, TA_OP_F64_PROMOTE_F32);
    }
}

/* A prefix of immutable primitives can fold directly on the operand stack.
 * A reference can change while a later argument runs. Keep it and the
 * remaining operands until all argument expressions have finished. */
static bool ta_math_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected a Math argument");
    uint8_t input = expr->types[--expr->depth];
    uint8_t kind = ta_math_methods[call->function].kind;
    uint8_t opcode = ta_math_methods[call->function].opcode;
    if (kind == TA_MATH_HOST || (kind == TA_MATH_UNARY && call->commas) ||
        (kind == TA_MATH_WORD && call->commas >= (opcode == TA_OP_I32_MUL ? 2u : 1u))) {
        if (input != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
        return true;
    }
    if (call->saved_slot || (input != TA_NUMBER && input != TA_BOOLEAN &&
            input != TA_NULL && input != TA_VOID && input != TA_STRING)) {
        ta_box_value(body, input);
        ++call->saved_slot; /* Number of deferred operands on the stack. */
        return true;
    }
    if (input == TA_BOOLEAN || input == TA_NULL) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
    else if (input == TA_VOID) ta_number_constant(&body->writer, ta_binary64_nan());
    else if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
    ta_lower_math_operand(body, kind, opcode, call->commas != 0);
    return true;
}

static void ta_empty_block(ta_writer *writer, uint8_t opcode);


/* A literal .test can bake each address into WASM. The protocol wrapper
 * accepts an image descriptor in a local and runs the same transition loop
 * for any compiled pattern. A real automaton has at least one column. */
static void ta_match_field(ta_writer *writer, const ta_regex_table *table, unsigned field)
{
    if (table->width) {
        uint32_t values[] = {table->classes, table->transitions, table->accepting, table->width, table->end_only};
        ta_integer(writer, values[field]);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, table->classes);
        ta_write_byte(writer, TA_OP_I32_LOAD);
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, (field + 2u) * 4u); /* source, flags, then five DFA fields */
    }
}

static void ta_match_accept(ta_writer *writer, const ta_regex_table *table, uint32_t state)
{
    ta_match_field(writer, table, 2);
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
}

static bool ta_emit_matcher(ta_reader *reader, ta_body *body, const ta_regex_table *table, bool cli)
{
    ta_function *function = body->function;
    uint32_t position = function->parameter_count + function->local_count;
    uint32_t state = position + 1, length = position + 2, string = position + 3;
    uint32_t unit = position + 4, best = position + 5;
    unsigned slots = cli ? 3u : (table->reverse ? 6u : 5u);
    if (position > TA_MAX_LOCALS - slots) return ta_error(reader, "regexp exceeds local workspace");
    for (unsigned i = 0; i < slots; ++i) function->local_types[function->local_count++] = TA_BOOLEAN;
    ta_writer *writer = &body->writer;
    if (cli) {
        ta_integer(writer, TA_INPUT_ADDRESS);
        ta_load(writer, TA_OP_I32_LOAD);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, string);
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_SET, length);
    if (table->reverse) {
        ta_integer(writer, UINT32_MAX);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, best);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, length);
    } else ta_integer(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    ta_integer(writer, 0);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state);
    ta_empty_block(writer, TA_OP_BLOCK);
    ta_empty_block(writer, TA_OP_LOOP);
    if (table->reverse) {
        /* Each acceptance is the start of a complete forward match. Retain
         * it and continue towards the beginning to find the leftmost start. */
        ta_match_accept(writer, table, state);
        if (table->end_only || !table->width) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
            ta_write_byte(writer, TA_OP_I32_EQZ);
            if (!table->width) {
                ta_match_field(writer, table, 4);
                ta_write_byte(writer, TA_OP_I32_EQZ);
                ta_write_byte(writer, TA_OP_I32_OR);
            }
            ta_write_byte(writer, TA_OP_I32_AND);
        }
        ta_empty_block(writer, TA_OP_IF);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, best);
        ta_write_byte(writer, TA_OP_END);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_index_instruction(writer, TA_OP_BR_IF, 1);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_integer(writer, 1);
        ta_write_byte(writer, TA_OP_I32_SUB);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    } else {
        if (!table->end_only) {
            ta_match_accept(writer, table, state);
            ta_index_instruction(writer, TA_OP_BR_IF, 1);
        }
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, length);
        ta_write_byte(writer, TA_OP_I32_GE_U);
        ta_index_instruction(writer, TA_OP_BR_IF, 1);
    }
    ta_index_instruction(writer, TA_OP_LOCAL_GET, state);
    ta_match_field(writer, table, 3);
    ta_write_byte(writer, TA_OP_I32_MUL);
    if (cli) {
        ta_integer(writer, TA_INPUT_ADDRESS + 4);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_write_byte(writer, TA_OP_I32_ADD);
        ta_load(writer, TA_OP_I32_LOAD8_U);
    } else {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, string);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_call_intrinsic(body, TA_INTRINSIC_STRING_CODE_UNIT);
        /* Values above byte range share character class zero. */
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, unit);
        ta_integer(writer, 256);
        ta_write_byte(writer, TA_OP_I32_LT_U);
        ta_write_byte(writer, TA_OP_IF);
        ta_write_byte(writer, TA_BOOLEAN);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, unit);
        ta_write_byte(writer, TA_OP_ELSE);
        ta_integer(writer, 128);
        ta_write_byte(writer, TA_OP_END);
    }
    ta_match_field(writer, table, 0);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_match_field(writer, table, 1);
    ta_write_byte(writer, TA_OP_I32_ADD);
    ta_load(writer, TA_OP_I32_LOAD8_U);
    ta_index_instruction(writer, TA_OP_LOCAL_SET, state);
    if (!table->reverse) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, position);
        ta_integer(writer, 1);
        ta_write_byte(writer, TA_OP_I32_ADD);
        ta_index_instruction(writer, TA_OP_LOCAL_SET, position);
    }
    ta_index_instruction(writer, TA_OP_BR, 0);
    ta_write_byte(writer, TA_OP_END);
    ta_write_byte(writer, TA_OP_END);
    if (table->reverse) {
        ta_index_instruction(writer, TA_OP_LOCAL_GET, best);
        ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
    } else ta_match_accept(writer, table, state);
    return !writer->failed;
}

static bool ta_match_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_bytes literal = ta_peek(reader).text;
    bool fold = literal.length >= 3 && literal.data[literal.length - 1] == 'i';
    size_t suffix = fold ? 2u : 1u;
    if (literal.length <= suffix || literal.data[literal.length - suffix] != '/')
        return ta_error(reader, "unsupported regexp flags");
    ta_bytes pattern = {literal.data + 1, literal.length - 1 - suffix};
    ++reader->position;
    if (!ta_expect(reader, ".") || !ta_expect(reader, "test") || !ta_expect(reader, "(")) return false;
    ta_regex_table table;
    if (!ta_compile_regex((ta_regex_request){pattern, fold, false}, &body->program->data, &table)) return ta_error(reader, "unsupported regexp pattern or automaton limit");
    body->program->export_memory = true;
    ta_reader look = *reader;
    if (body->function->arguments_main && ta_equal(ta_peek(&look).text, body->function->parameters[0])) {
        ++look.position;
        if (ta_take(&look, "[") && ta_take(&look, "0") && ta_take(&look, "]") && ta_take(&look, ")")) {
            *reader = look;
            body->program->input_memory = true;
            if (!ta_emit_matcher(reader, body, &table, true)) return false;
            expression->types[expression->depth++] = TA_BOOLEAN;
            expression->wants_operand = false;
            return true;
        }
    }
    ta_regex_table *saved = ta_allocate(body->program->scratch, sizeof *saved, _Alignof(ta_regex_table));
    if (!saved) return ta_error(reader, "regexp exceeds compiler workspace");
    *saved = table;
    expression->operators[expression->count++] = (ta_operator){.kind = TA_REGEX_CALL, .base = expression->depth, .matcher = saved};
    return true;
}

static bool ta_emit_bigint(ta_reader *reader, ta_body *body, ta_bytes literal)
{
    ta_arena *arena = &reader->compilation->arena;
    size_t mark = arena->used;
    ta_bigint *value = ta_bigint_literal(arena, literal);
    ta_buffer *data = &body->program->data;
    ta_buffer encoded = {data->data + data->length, data->capacity - data->length, 0};
    bool good = value != NULL && ta_bigint_encode(value, &encoded, TA_BIGINT_MAGNITUDE);
    arena->used = mark;
    if (!good) return ta_error(reader, "invalid BigInt literal or BigInt workspace exhausted");
    body->program->export_memory = true;
    ta_integer(&body->writer, (uint32_t)data->length);
    ta_integer(&body->writer, (uint32_t)encoded.length);
    ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_LITERAL);
    data->length += encoded.length;
    return true;
}

/* An image owns its literals. Reading length or choosing a literal through
 * a branch needs no invocation heap allocation or host call. */
static bool ta_intern_string(ta_reader *reader, ta_body *body, ta_token literal, uint32_t *offset, ta_bytes *decoded_units)
{
    ta_buffer *data = &body->program->data;
    size_t start = data->length;
    if (data->capacity - start < 4) return ta_error(reader, "literal data workspace exhausted");
    data->length += 4;
    bool decoded = literal.kind == TA_LITERAL_REGEX ?
        true : literal.kind == TA_WORD ? ta_identifier_string(literal.text, data) :
        literal.kind == TA_TEMPLATE_CHUNK ? ta_template_decode(literal.text, data) : ta_string_decode(literal.text, data);
    if (literal.kind == TA_LITERAL_REGEX) {
        ta_buffer raw = {data->data + data->length, data->capacity - data->length, 0};
        decoded = ta_tinyscript_decode_utf8(literal.text, &raw) == TA_TINYSCRIPT_OK;
        data->length += raw.length;
    }
    if (!decoded) return ta_error(reader, "invalid string or literal data workspace exhausted");
    uint32_t units = (uint32_t)((data->length - start - 4) / 2);
    for (unsigned index = 0; index < 4; ++index)
        data->data[start + index] = (uint8_t)(units >> (8 * index));
    body->program->export_memory = true;
    ta_bytes entry = {data->data + start, data->length - start};
    uint32_t hash = 2166136261u;
    for (size_t i = 4; i < entry.length; ++i) hash = (hash ^ entry.data[i]) * 16777619u;
    uint32_t *slot = &body->program->literal_offsets[hash % 256];
    if (*slot && entry.length <= start - (*slot - 1) &&
        ta_equal(entry, (ta_bytes){data->data + (*slot - 1), entry.length})) {
        data->length = start;
        start = *slot - 1;
    } else {
        *slot = (uint32_t)start + 1;
    }
    if (decoded_units) *decoded_units = (ta_bytes){data->data + start + 4, entry.length - 4};
    *offset = (uint32_t)start;
    return true;
}

static bool ta_regex_literal(ta_bytes literal, ta_regex_request *request)
{
    size_t slash = literal.length;
    while (slash > 1 && literal.data[slash - 1] != '/') --slash;
    if (slash < 2) return false;
    ta_bytes flags = {literal.data + slash, literal.length - slash};
    if (flags.length && !ta_equal(flags, ta_text("i"))) return false;
    *request = (ta_regex_request){{literal.data + 1, slash - 2}, flags.length != 0, true};
    return true;
}

static ta_compiled_pattern *ta_pattern_at(const ta_program *program, ta_regex_request request)
{
    for (ta_compiled_pattern *p = program->patterns; p; p = p->next)
        if (p->fold == request.ignore_case && ta_equal(p->source, request.pattern)) return p;
    return NULL;
}

static bool ta_collect_pattern(ta_reader *reader, ta_body *body, ta_token literal)
{
    bool text = literal.kind != TA_LITERAL_REGEX;
    uint32_t spelling;
    ta_regex_request request = {.reverse = true};
    if (text) {
        ta_bytes units;
        if (!ta_intern_string(reader, body, literal, &spelling, &units)) return false;
        uint8_t *bytes = ta_allocate(body->program->scratch, literal.text.length, 1);
        ta_buffer raw = {bytes, literal.text.length, 0};
        if (!bytes || !ta_string_utf8(units, &raw)) return false;
        request.pattern = (ta_bytes){raw.data, raw.length};
    } else {
        if (!ta_regex_literal(literal.text, &request)) return ta_error(reader, "unsupported regexp flags");
        if (!ta_intern_string(reader, body, (ta_token){.kind = TA_LITERAL_REGEX, .text = request.pattern}, &spelling, NULL)) return false;
    }
    ta_compiled_pattern *known = ta_pattern_at(body->program, request);
    if (known) { known->string_argument |= text; return true; }
    ta_regex_table table;
    if (!ta_compile_regex(request, &body->program->data, &table)) {
        /* An ordinary object can accept arbitrary text in its own search()
         * method. Defer unsupported string patterns to the built-in call. */
        return text || ta_error(reader, "unsupported regexp pattern or automaton limit");
    }
    uint32_t flags;
    ta_token flag_text = {.kind = TA_LITERAL_REGEX, .text = ta_text(request.ignore_case ? "i" : "")};
    if (!ta_intern_string(reader, body, flag_text, &flags, NULL)) return false;
    ta_compiled_pattern *item = ta_allocate(body->program->scratch, sizeof *item, _Alignof(ta_compiled_pattern));
    if (!item) return false;
    ta_buffer *data = &body->program->data;
    *item = (ta_compiled_pattern){body->program->patterns, request.pattern, spelling, (uint32_t)data->length, request.ignore_case, text};
    body->program->patterns = item;
    uint32_t fields[] = {spelling, flags, table.classes, table.transitions, table.accepting, table.width, table.end_only};
    ta_writer writer = {data, false};
    for (unsigned i = 0; i < sizeof fields / sizeof fields[0]; ++i)
        for (unsigned shift = 0; shift < 32; shift += 8)
            ta_write_byte(&writer, (uint8_t)(fields[i] >> shift));
    return !writer.failed && data->length <= TA_INPUT_ADDRESS;
}

static bool ta_collect_regexes(ta_compilation *compilation, ta_program *program)
{
    bool search = false;
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        ta_tokens *source = &program->sources[i];
        for (unsigned j = 0; j < source->count; ++j) {
            ta_token token = source->tokens[j];
            if (ta_is(token, "search") || ta_is(token, "'search'") || ta_is(token, "\"search\"")) search = true;
            if (ta_is(token, "RegExp")) program->regex_objects = true;
            if (token.kind == TA_LITERAL_REGEX && !(j + 3 < source->count && ta_is(source->tokens[j + 1], ".") &&
                    ta_is(source->tokens[j + 2], "test") && ta_is(source->tokens[j + 3], "("))) program->regex_objects = true;
        }
    }
    program->regex_objects |= search;
    if (!program->regex_objects) return true;
    if (!program->arity) program->arity = 1;
    ta_body literals = {.program = program};
    for (unsigned i = 0; i < compilation->source_count; ++i) {
        ta_tokens *source = &program->sources[i];
        ta_reader reader = {compilation, source, i, 0};
        if (i == 0 && !ta_collect_pattern(&reader, &literals, (ta_token){.kind = TA_LITERAL_STRING, .text = ta_text("''")})) return false;
        for (; reader.position < source->count; ++reader.position) {
            ta_token token = ta_peek(&reader);
            bool static_argument = reader.position >= 2 && token.kind == TA_LITERAL_STRING &&
                ta_is(source->tokens[reader.position - 1], "(") && ta_is(source->tokens[reader.position - 2], "search");
            if ((token.kind == TA_LITERAL_REGEX || static_argument) && !ta_collect_pattern(&reader, &literals, token)) return false;
        }
    }
    return true;
}

static bool ta_emit_string(ta_reader *reader, ta_body *body, ta_token literal)
{
    uint32_t offset;
    if (!ta_intern_string(reader, body, literal, &offset, NULL)) return false;
    ta_integer(&body->writer, offset);
    return true;
}

/* Globals that are still pending in the profile have a distinct diagnostic.
 * An arbitrary unbound identifier is valid source and can throw at runtime. */
static int ta_global_type(ta_token name)
{
    for (size_t i = 0; i < sizeof ta_global_names / sizeof ta_global_names[0]; ++i)
        if (ta_is(name, ta_global_names[i].name)) return ta_global_names[i].type;
    return -1;
}

static bool ta_throw_error(ta_reader *reader, ta_body *body, uint32_t kind, ta_bytes message)
{
    ta_integer(&body->writer, kind);
    if (!ta_emit_string(reader, body, (ta_token){.kind = TA_WORD, .text = message})) return false;
    ta_box_value(body, TA_STRING);
    ta_box_value(body, TA_VOID);
    ta_call_intrinsic(body, TA_INTRINSIC_ERROR_NEW);
    ta_box_value(body, TA_RECORD);
    body->program->exception_tag = true;
    ta_index_instruction(&body->writer, TA_OP_THROW, 0);
    return true;
}

static bool ta_reference_error(ta_reader *reader, ta_body *body, ta_token name, bool initializing)
{
    ta_bytes suffix = ta_text(initializing ? " is uninitialized" : " is not defined");
    uint8_t *text = ta_allocate(body->program->scratch, name.text.length + suffix.length, 1);
    if (!text) return ta_error(reader, "reference diagnostic exceeds compiler workspace");
    ta_copy(text, name.text.data, name.text.length);
    ta_copy(text + name.text.length, suffix.data, suffix.length);
    return ta_throw_error(reader, body, TA_ERROR_REFERENCEERROR, (ta_bytes){text, name.text.length + suffix.length});
}

static void ta_environment_op(ta_body *body, uint32_t name, uint32_t operation)
{
    ta_integer(&body->writer, name);
    ta_integer(&body->writer, operation);
    ta_call_intrinsic(body, TA_INTRINSIC_SCRIPT_ENVIRONMENT);
}

static void ta_global_has(ta_body *body, uint32_t name)
{
    if (body->program->script_entries) {
        ta_environment_op(body, name, TA_ENV_PRESENT);
        ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
        return;
    }
    ta_integer(&body->writer, name);
    ta_box_value(body, TA_STRING);
    ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
    ta_box_value(body, TA_RECORD);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_HAS);
}

static bool ta_require_reference(ta_reader *reader, ta_body *body, ta_token name)
{
    ta_write_byte(&body->writer, TA_OP_I32_EQZ);
    ta_empty_block(&body->writer, TA_OP_IF);
    if (!ta_reference_error(reader, body, name, false)) return false;
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

/* A compound assignment or update reads its reference before evaluating the
 * RHS. After this check the ordinary binding emitter can use the global key. */
static bool ta_global_update_target(ta_reader *reader, ta_body *body, ta_token name, ta_binding *out)
{
    if (!name.identifier || ta_callable(body->program, reader->source_index, name.text) != UINT32_MAX)
        return ta_error(reader, "unsupported update target");
    uint32_t key;
    if (!ta_intern_string(reader, body, name, &key, NULL)) return false;
    ta_global_has(body, key);
    if (!ta_require_reference(reader, body, name)) return false;
    *out = (ta_binding){.name = name.text, .slot = key, .global = true, .writable = true,
                        .type = TA_DYNAMIC, .declaration = UINT32_MAX};
    return true;
}

static bool ta_global_read(ta_reader *reader, ta_body *body, ta_token name, bool required)
{
    if (required) {
        for (size_t i = 1; i < sizeof ta_initial_globals / sizeof ta_initial_globals[0]; ++i) {
            unsigned id = ta_initial_globals[i];
            if (ta_is(name, ta_native_methods[id].name)) {
                ta_integer(&body->writer, id);
                ta_call_intrinsic(body, TA_INTRINSIC_READ_INTRINSIC_BINDING);
                return true;
            }
        }
    }
    uint32_t offset;
    if (!ta_intern_string(reader, body, name, &offset, NULL)) return false;
    if (body->program->script_entries || ta_is(name, "Number") || ta_is(name, "BigInt") ||
        ta_is(name, "String") || ta_is(name, "Object")) {
        ta_environment_op(body, offset, required ? TA_ENV_READ : TA_ENV_OPTIONAL);
        return true;
    }
    if (required) {
        ta_global_has(body, offset);
        if (!ta_require_reference(reader, body, name)) return false;
    }
    ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
    ta_integer(&body->writer, offset);
    ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_READ_FIELD);
    return true;
}

/* A bare unresolved reference under typeof has a special evaluation rule.
 * Member access and calls still evaluate the reference normally. */
static bool ta_typeof_reference(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_reader look = *reader;
    uint32_t groups = 0;
    while (ta_take(&look, "(")) ++groups;
    ta_token name = ta_peek(&look);
    if (name.kind != TA_WORD || ta_is(name, "true") || ta_is(name, "false") || ta_is(name, "null") ||
        ta_is(name, "undefined") || ta_is(name, "NaN") || ta_is(name, "Infinity") || ta_is(name, "typeof") ||
        ta_is(name, "new") || ta_is(name, "void") || ta_local(body, name.text) != NULL) return false;
    ++look.position;
    while (groups != 0) {
        if (!ta_take(&look, ")")) return false;
        --groups;
    }
    ta_token next = ta_peek(&look);
    if (ta_is(next, ".") || ta_is(next, "[") || ta_is(next, "(") || ta_is(next, "?.")) return false;
    if (ta_equal(name.text, body->initializing) || ta_module_name(body->program, reader->source_index, name.text)) return false;
    int global = ta_global_type(name);
    if (!name.identifier && global < 0) return false;
    if (ta_callable(body->program, reader->source_index, name.text) != UINT32_MAX)
        ta_emit_type_name(&body->writer, TA_NAME_FUNCTION);
    else if (global >= 0 && !ta_is(name, "globalThis"))
        ta_emit_type_name(&body->writer, (unsigned)global);
    else {
        if (!ta_global_read(reader, body, name, false)) return false;
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TYPEOF);
    }
    reader->position = look.position;
    expr->types[expr->depth++] = TA_STRING;
    expr->wants_operand = false;
    return true;
}

/* Static Array factories and instance methods share argument evaluation.
 * A fresh receiver is private until construction completes. */
static bool ta_array_factory(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    bool construct = ta_take(reader, "new");
    ++reader->position; /* Array */
    uint8_t operation = TA_INTRINSIC_ARRAY_SINGLE;
    if (!construct && ta_take(reader, ".")) {
        if (ta_take(reader, "prototype")) {
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_PROTOTYPE);
            expr->types[expr->depth++] = TA_ARRAY;
            expr->wants_operand = false;
            return true;
        }
        if (ta_take(reader, "isArray")) operation = TA_INTRINSIC_ARRAY_IS_ARRAY;
        else if (ta_take(reader, "of")) operation = TA_INTRINSIC_ARRAY_APPEND;
        else return ta_error(reader, "unsupported static Array method");
    }
    if (!ta_collection_types(reader, false)) return false;
    if (operation != TA_INTRINSIC_ARRAY_IS_ARRAY) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    if (construct && !ta_is(ta_peek(reader), "(")) {
        expr->types[expr->depth++] = TA_ARRAY;
        expr->wants_operand = false;
        return true;
    }
    if (!ta_expect(reader, "(")) return false;
    expr->operators[expr->count++] = (ta_operator){.kind = TA_ARRAY_CALL, .base = expr->depth,
        .function = operation, .value_type = operation == TA_INTRINSIC_ARRAY_IS_ARRAY ? TA_BOOLEAN : TA_ARRAY};
    return true;
}

static bool ta_is_new_target(const ta_token *tokens, uint32_t i, uint32_t end)
{
    return i + 2 < end && ta_is(tokens[i], "new") && ta_is(tokens[i + 1], ".") && ta_is(tokens[i + 2], "target");
}

/* Arrows share their enclosing function's new.target. Ordinary children have
 * their own binding. Skip their entire token spans, including nested arrows. */
static bool ta_uses_frame_binding(const ta_program *program, const ta_function *source, unsigned kinds)
{
    const ta_token *tokens = program->sources[source->source].tokens;
    for (uint32_t i = source->body; i < source->end; ++i) {
        if (tokens[i].closure) {
            const ta_lexical *child = program->closures[tokens[i].closure - 1];
            if (!child->arrow) { i = child->after - 1; continue; }
        }
        if ((kinds & TA_FRAME_TARGET) && ta_is_new_target(tokens, i, source->end)) return true;
        if (ta_is(tokens[i], "super") && i + 1 < source->end) {
            unsigned use = ta_is(tokens[i + 1], "(") ? TA_FRAME_SUPER_CALL : TA_FRAME_SUPER_PROPERTY;
            if (kinds & use) return true;
        }
    }
    return false;
}

static bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name)
{
    if (ta_equal(name, ta_text("class.fields"))) {
        if (fn->arrow) return ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL);
        for (const ta_class_field *f = fn->fields; f; f = f->next) if (f->kind == TA_FIELD_INSTANCE) return true;
        return false;
    }
    if (ta_equal(name, ta_text("new.target"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_TARGET | TA_FRAME_SUPER_CALL);
    if (ta_equal(name, ta_text("super.callee"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL);
    if (ta_equal(name, ta_text("super.home"))) return fn->arrow && ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_PROPERTY);
    if (fn->arrow && ta_equal(name, ta_text("this")) &&
        ta_uses_frame_binding(program, &fn->source, TA_FRAME_SUPER_CALL | TA_FRAME_SUPER_PROPERTY)) return true;
    if (!fn->arrow && ta_equal(name, ta_text("this"))) return false;
    if (!fn->declaration && fn->source.name.length && ta_equal(fn->source.name, name)) return false;
    for (uint32_t i = 0; i < fn->source.parameter_count; ++i)
        if (ta_equal(fn->source.parameters[i], name)) return false;
    const ta_token *tokens = program->sources[fn->source.source].tokens;
    for (uint32_t i = fn->source.body; i < fn->source.end; ++i) {
        if (tokens[i].closure) { i = program->closures[tokens[i].closure - 1]->after - 1; continue; }
        if (tokens[i].function_var && ta_equal(tokens[i].text, name)) return false;
    }
    for (uint32_t i = fn->source.body; i < fn->source.end; ++i)
        if (tokens[i].kind == TA_WORD && ta_equal(tokens[i].text, name) &&
            (i == fn->source.body || !ta_is(tokens[i - 1], "."))) return true;
    return false;
}

static bool ta_captured(const ta_body *body, ta_bytes name)
{
    const ta_program *program = body->program;
    for (uint32_t i = 0; i < program->closure_count; ++i)
        if (program->closures[i]->owner == body->owner && ta_lexical_uses(program, program->closures[i], name))
            return true;
    return false;
}

static bool ta_emit_closure(ta_reader *reader, ta_body *body, uint32_t id)
{
    ta_program *program = body->program;
    ta_lexical *fn = program->closures[id - 1];
    uint32_t slots[TA_MAX_LOCALS], count = 0;
    ta_capture captures[TA_MAX_LOCALS];
    for (uint32_t i = 0; i < body->binding_count; ++i) {
        const ta_binding *b = &body->bindings[i];
        if (!b->cell || ta_local(body, b->name) != b || !ta_lexical_uses(program, fn, b->name)) continue;
        slots[count] = b->slot;
        captures[count++] = (ta_capture){.name = b->name, .shape = b->shape, .host_layout = b->host_layout, .writable = b->writable};
    }
    if (count && !fn->captures) {
        /* Capture layouts survive speculative emission rollback. The inventory
         * reserved storage for each lexical site before emitting any bodies. */
        return ta_error(reader, "missing closure layout");
    }
    if (count) ta_copy(fn->captures, captures, count * sizeof captures[0]);
    fn->capture_count = count;
    uint32_t definition = program->definitions + id - 1;
    program->addressed[definition] = true;
    ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + definition);
    /* A method using super reserves one private cell for its home object.
     * Its defining literal supplies that cell after the owner exists. */
    ta_integer(&body->writer, count + (fn->home ? 1u : 0u));
    ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_NEW);
    for (uint32_t i = 0; i < count; ++i) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[i]);
        ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CAPTURE);
    }
    if (fn->home) {
        ta_write_byte(&body->writer, TA_OP_I64_CONST);
        ta_write_signed64(&body->writer, TA_UNBOUND_HOME);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        ta_call_intrinsic(body, TA_INTRINSIC_CLOSURE_CAPTURE);
    }
    reader->position = fn->after;
    return true;
}

typedef enum { TA_DISCARD_UPDATE, TA_PREFIX_UPDATE, TA_POSTFIX_UPDATE } ta_update_result;

static bool ta_update_token(ta_token token)
{
    return ta_is(token, "++") || ta_is(token, "--");
}

static bool ta_widen_binding(ta_reader *reader, ta_body *body, const ta_binding *binding, const char *reason)
{
    if (!body->original_intrinsics && binding && binding->writable && !binding->cell && binding->declaration && binding->declaration != UINT32_MAX) {
        ta_token *declaration = &reader->source->tokens[binding->declaration - 1];
        if (!declaration->widened) {
            declaration->widened = true;
            body->widen_local = true;
            return false;
        }
    }
    return ta_error(reader, reason);
}

static void ta_check_initialized(ta_body *body, uint32_t flag)
{
    if (!flag) return;
    ta_index_instruction(&body->writer, TA_OP_GLOBAL_GET, flag - 1);
    ta_call_intrinsic(body, TA_INTRINSIC_MODULE_INITIALIZED);
}

static void ta_get_binding(ta_body *body, const ta_binding *b)
{
    if (b->global) {
        if (body->program->script_entries) ta_environment_op(body, b->slot, TA_ENV_READ);
        else {
            ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_OBJECT);
            ta_integer(&body->writer, b->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_READ_FIELD);
        }
        return;
    }
    ta_check_initialized(body, b->flag);
    ta_index_instruction(&body->writer, b->module ? TA_OP_GLOBAL_GET : TA_OP_LOCAL_GET, b->slot);
    if (b->cell) ta_call_intrinsic(body, TA_INTRINSIC_CELL_READ);
}

static void ta_set_binding(ta_body *body, const ta_binding *b)
{
    if (b->global) {
        ta_integer(&body->writer, b->slot);
        ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_PUT);
        return;
    }
    ta_check_initialized(body, b->flag);
    if (b->cell) ta_call_intrinsic(body, TA_INTRINSIC_CELL_WRITE);
    else ta_index_instruction(&body->writer, b->module ? TA_OP_GLOBAL_SET : TA_OP_LOCAL_SET, b->slot);
}

static bool ta_update_local(ta_reader *reader, ta_body *body, const ta_binding *binding, uint8_t opcode,
                            ta_update_result result)
{
    if (binding && !binding->writable) {
        reader->position += 2;
        ta_get_binding(body, binding);
        ta_box_value(body, binding->type);
        ta_integer(&body->writer, 0);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        return ta_throw_error(reader, body, TA_ERROR_TYPEERROR, ta_text("Assignment to a read-only binding"));
    }
    if (!binding || (binding->type != TA_NUMBER &&
        binding->type != TA_DYNAMIC && binding->type != TA_BIGINT))
        return ta_widen_binding(reader, body, binding, "update needs a writable numeric or dynamically typed local");
    uint32_t saved = 0;
    if (result == TA_POSTFIX_UPDATE || (result == TA_PREFIX_UPDATE && binding->cell)) {
        saved = ta_scratch_slot(body, binding->type);
        if (saved == UINT32_MAX) return ta_error(reader, "update exceeds local limit");
    }
    reader->position += 2;
    if (binding->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, binding->slot);
    ta_get_binding(body, binding);
    if (result == TA_POSTFIX_UPDATE) {
        if (binding->type == TA_DYNAMIC) {
            /* Preserve ToNumeric(old), including signed zero and BigInt. */
            ta_integer(&body->writer, 0);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        }
        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    }
    if (binding->type == TA_NUMBER) {
        ta_number_constant(&body->writer, 1);
        ta_write_byte(&body->writer, opcode);
    } else {
        ta_box_value(body, binding->type);
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, opcode == TA_OP_F64_ADD ? 1 : -1);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_UPDATE);
        if (binding->type == TA_BIGINT) ta_write_byte(&body->writer, TA_OP_I32_WRAP_I64);
    }
    if (result == TA_PREFIX_UPDATE && binding->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
    ta_set_binding(body, binding);
    if (result == TA_PREFIX_UPDATE && !binding->cell) ta_get_binding(body, binding);
    else if (result != TA_DISCARD_UPDATE) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    return true;
}

static unsigned ta_math_method(ta_token name)
{
    size_t count = sizeof ta_math_methods / sizeof ta_math_methods[0];
    for (unsigned i = 0; i < count; ++i) if (ta_is(name, ta_math_methods[i].name)) return i;
    return (unsigned)count;
}

static bool ta_store_cell_local(ta_reader *, ta_body *, ta_binding *);

static bool ta_class_runtime_name(ta_reader *r, ta_body *body, uint32_t start)
{
    if (!body->lexical || body->lexical->named_class != start + 1) return true;
    const ta_binding *key = ta_local(body, ta_text("field.key"));
    if (!key) return ta_error(r, "missing computed class name");
    ta_get_binding(body, key);
    ta_call_intrinsic(body, TA_INTRINSIC_FUNCTION_NAME);
    return true;
}

/* Keep the class identity on the WASM operand stack until every key has
 * executed. Its immutable lexical self-name remains in TDZ through that
 * evaluation. Methods close over the cell initialized at the closing brace. */
static bool ta_class_start(ta_reader *r, ta_body *body, ta_expression *expr)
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
        ta_box_value(body, TA_ARRAY);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(r, body, fields)) return false;
    }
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
static bool ta_initialize_fields(ta_reader *r, ta_body *body, const ta_class_field *fields, bool instance)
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
            ta_call_definition(body, TA_MAX_FUNCTIONS);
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
static ta_operator *ta_delete_subject(const ta_reader *reader, ta_expression *expr, uint32_t count, uint32_t after)
{
    while (count) {
        uint8_t kind = expr->operators[count - 1].kind;
        if (kind == TA_OPTIONAL_CHAIN) { --count; continue; }
        if (kind != TA_GROUP) break;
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

/* Modules are strict. Scripts and their nested functions inherit a strict
 * directive from any enclosing body, including a Script containing arrows. */
/* Grouping ends a short-circuit chain but preserves a property Reference
 * for a subsequent call. Keep its evaluated receiver until that opening
 * parenthesis, including an optional call after a getter. */
static uint32_t ta_delayed_call(const ta_reader *reader, const ta_expression *expr, uint32_t count, uint32_t after)
{
    bool grouped = false;
    while (count) {
        uint8_t kind = expr->operators[count - 1].kind;
        if (kind == TA_OPTIONAL_CHAIN) { --count; continue; }
        if (kind != TA_GROUP || after >= reader->source->count || !ta_is(reader->source->tokens[after], ")")) break;
        --count;
        ++after;
        grouped = true;
    }
    if (count && expr->operators[count - 1].kind == TA_NEW_TARGET) return 0;
    bool optional = after < reader->source->count && ta_is(reader->source->tokens[after], "?.");
    if (optional) ++after;
    return (grouped || optional) && after < reader->source->count && ta_is(reader->source->tokens[after], "(") ? after + 1 : 0;
}

static bool ta_strict_delete(const ta_reader *reader, const ta_body *body)
{
    const ta_program *p = body->program;
    if (!p->script_entries || ta_peek(reader).class_strict) return true;
    uint32_t owner = body->owner;
    while (owner < p->definitions + p->closure_count) {
        const ta_lexical *child = owner < p->definitions ? NULL : p->closures[owner - p->definitions];
        const ta_function *fn = child ? &child->source : &p->functions[owner];
        const ta_tokens *source = &p->sources[fn->source];
        if (!child || !child->expression) {
            for (uint32_t i = fn->body; i < fn->end && source->tokens[i].kind == TA_LITERAL_STRING; ++i) {
                ta_token directive = source->tokens[i];
                ta_reader end = {reader->compilation, source, fn->source, i + 1};
                bool semi = i + 1 < fn->end && ta_is(source->tokens[i + 1], ";");
                if (!semi && i + 1 < fn->end && !ta_line_break(&end)) break;
                if (ta_is(directive, "\"use strict\"") || ta_is(directive, "'use strict'")) return true;
                if (semi) ++i;
            }
        }
        if (!child) return !fn->script;
        owner = child->owner;
    }
    return true;
}

/* The actual receiver is checked before a computed key runs. Its method's
 * home prototype is read afterwards: the key may change that prototype. */
static bool ta_assignment_opcode(ta_token, uint8_t *);
static bool ta_super_get(ta_reader *r, ta_body *body, ta_expression *expr)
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
           groups < expr->count && expr->operators[expr->count - 1 - groups].kind == TA_GROUP) {
        ++after; ++groups;
    }
    uint8_t assignment;
    if (after < r->source->count && ta_assignment_opcode(r->source->tokens[after], &assignment)) {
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

static const ta_lexical *ta_nonarrow_scope(const ta_body *body)
{
    const ta_lexical *scope = body->lexical;
    while (scope && scope->arrow)
        scope = scope->owner < body->program->definitions ? NULL : body->program->closures[scope->owner - body->program->definitions];
    return scope;
}

static bool ta_operand(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_token token = ta_peek(reader);
    if (ta_is(token, "arguments") || (ta_is(token, "typeof") && reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "arguments"))) {
        const ta_lexical *scope = ta_nonarrow_scope(body);
        if (scope && scope->initializer) return ta_error(reader, "arguments is forbidden in a class initializer");
    }
    if (ta_is(token, "delete")) {
        ++reader->position;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_DELETE_EXPRESSION, .precedence = 11,
            .base = expression->depth, .opcode = ta_strict_delete(reader, body)};
        return true;
    }
    bool identifier = token.identifier || ta_is(token, "undefined") || ta_is(token, "NaN") || ta_is(token, "Infinity");
    /* Some builtin members have direct value lowerings. Deletion requires
     * the property reference on the live global object instead. */
    bool property_global = reader->position + 2 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], ".") &&
        (ta_delete_subject(reader, expression, expression->count, reader->position + 3) ||
         ta_delayed_call(reader, expression, expression->count, reader->position + 3));
    bool optional_global = reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "?.");
    if ((property_global || optional_global) &&
        token.identifier && !ta_local(body, token.text) &&
        !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX) {
        if (!ta_global_read(reader, body, token, true)) return false;
        ++reader->position;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }
    ta_operator *deletion = identifier ? ta_delete_subject(reader, expression, expression->count, reader->position + 1) : NULL;
    if (deletion) {
        if (deletion->opcode) return ta_error(reader, "cannot delete an unqualified identifier in strict code");
        const ta_binding *binding = ta_local(body, token.text);
        if (binding && !binding->global) ta_integer(&body->writer, 0);
        else {
            uint32_t name;
            if (!ta_intern_string(reader, body, token, &name, NULL)) return false;
            ta_environment_op(body, name, TA_ENV_DELETE);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TRUTH);
        }
        deletion->function = 1;
        ++reader->position;
        expression->types[expression->depth++] = TA_BOOLEAN;
        expression->wants_operand = false;
        return true;
    }
    if (ta_is_new_target(reader->source->tokens, reader->position, reader->source->count)) {
        const ta_binding *target = ta_local(body, ta_text("new.target"));
        if (!target) return ta_error(reader, "new.target requires an enclosing function");
        if (target->type == TA_VOID) ta_box_value(body, TA_VOID);
        else ta_get_binding(body, target);
        reader->position += 3;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }
    if (token.identifier && ta_equal(token.text, body->initializing) && !ta_local(body, token.text)) {
        if (!ta_reference_error(reader, body, token, true)) return false;
        ++reader->position;
        expression->types[expression->depth++] = TA_DYNAMIC;
        expression->wants_operand = false;
        return true;
    }

    if (reader->position + 1 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 1];
        bool prefix = ta_update_token(token);
        if (prefix || (token.kind == TA_WORD && ta_update_token(next) && ta_same_line_after(reader))) {
            ta_binding location;
            ta_binding *binding = ta_resolve_value(reader, body, prefix ? next.text : token.text, &location);
            if (prefix && reader->position + 2 < reader->source->count) {
                ta_token tail = reader->source->tokens[reader->position + 2];
                if (ta_is(tail, ".") || ta_is(tail, "[") || ta_is(tail, "(") || ta_is(tail, "?."))
                    return ta_error(reader, "member update is unsupported");
            }
            uint8_t opcode = ta_is(prefix ? token : next, "++") ? TA_OP_F64_ADD : TA_OP_F64_SUB;
            if (!binding) {
                if (!ta_global_update_target(reader, body, prefix ? next : token, &location)) return false;
                binding = &location;
            }
            if (!ta_update_local(reader, body, binding, opcode, prefix ? TA_PREFIX_UPDATE : TA_POSTFIX_UPDATE)) return false;
            expression->types[expression->depth++] = binding->type;
            expression->wants_operand = false;
            return true;
        }
    }
    if (token.identifier && !ta_local(body, token.text)) {
        const ta_module_binding *b = ta_module_name(body->program, reader->source_index, token.text);
        if (b) {
            ta_check_initialized(body, b->flag);
            ta_index_instruction(&body->writer, TA_OP_GLOBAL_GET, b->index);
            expression->types[expression->depth++] = b->type;
            expression->wants_operand = false;
            ++reader->position;
            return true;
        }
    }
    if (ta_is(token, "exchange") && reader->compilation->sources[reader->source_index].text.data == ta_host_source) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 2, .function = TA_INTRINSIC_HOST_REQUEST, .value_type = TA_DYNAMIC};
        return true;
    }
    if (body->library && body->reducer && (ta_is(token, "numericReducer") || ta_is(token, "numberSpan"))) {
        bool numeric = ta_is(token, "numericReducer");
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = numeric ? TA_REDUCER_CALL : TA_OBJECT_CALL, .base = expression->depth, .opcode = 3,
            .function = numeric ? body->reducer - 1 : TA_INTRINSIC_ARRAY_NUMBER_SPAN,
            .value_type = TA_NUMBER, .code_start = body->writer.output->length};
        return true;
    }
    if (body->library && (ta_is(token, "invokeCallback") || ta_is(token, "requireCallable"))) {
        bool invoke = ta_is(token, "invokeCallback");
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){
            .kind = invoke ? TA_METHOD_CALL : TA_OBJECT_CALL, .base = expression->depth,
            .opcode = invoke ? (uint8_t)(2 + body->program->arity) : 1,
            .function = TA_INTRINSIC_DISPATCH_SLOT, .value_type = invoke ? TA_DYNAMIC : TA_BOOLEAN};
        return true;
    }
    if (body->library && ta_is(token, "speciesKey")) {
        ++reader->position;
        ta_integer(&body->writer, (uint32_t)TA_WELL_KNOWN_SPECIES);
        expression->types[expression->depth++] = TA_SYMBOL;
        expression->wants_operand = false;
        return true;
    }
    if (body->library && ta_is(token, "speciesResult")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_FUNCTION_CALL, .base = expression->depth,
            .function = body->program->species_result, .code_start = body->writer.output->length};
        return true;
    }
    if (body->library && ta_is(token, "defaultSpecies")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 1, .function = TA_INTRINSIC_ARRAY_DEFAULT_SPECIES, .value_type = TA_BOOLEAN};
        return true;
    }
    if (body->library && ta_is(token, "defineResult")) {
        ++reader->position;
        if (!ta_expect(reader, "(")) return false;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
            .opcode = 3, .function = TA_INTRINSIC_ARRAY_DEFINE_ELEMENT, .value_type = TA_DYNAMIC};
        return true;
    }
    if (body->library && ta_is(token, "failEmptyReduce")) {
        ++reader->position;
        if (!ta_expect(reader, "(") || !ta_expect(reader, ")")) return false;
        ta_call_intrinsic(body, TA_INTRINSIC_EMPTY_REDUCE);
        ta_write_byte(&body->writer, TA_OP_DROP);
        expression->types[expression->depth++] = TA_VOID;
        expression->wants_operand = false;
        return true;
    }
    if (ta_take(reader, "super")) {
        const ta_binding *callee = ta_local(body, ta_text("super.callee"));
        const ta_binding *target = ta_local(body, ta_text("new.target"));
        const ta_binding *self = ta_local(body, ta_text("this"));
        if (ta_is(ta_peek(reader), ".") || ta_is(ta_peek(reader), "[")) {
            if (!self || !ta_local(body, ta_text("super.home"))) return ta_error(reader, "super property requires an enclosing method");
            ta_get_binding(body, self);
            ta_write_byte(&body->writer, TA_OP_DROP);
            if (ta_take(reader, "[")) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_SUPER_KEY, .base = expression->depth};
                return true;
            }
            ++reader->position;
            ta_token key = ta_peek(reader);
            uint32_t name;
            if (key.kind != TA_WORD || !ta_intern_string(reader, body, key, &name, NULL)) return false;
            ta_integer(&body->writer, name);
            ta_box_value(body, TA_STRING);
            ++reader->position;
            return ta_super_get(reader, body, expression);
        }
        if (!ta_take(reader, "(") || !callee || !target || !self || !self->cell)
            return ta_error(reader, "super() requires a derived constructor");
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, self->slot);
        ta_get_binding(body, target);
        ta_get_binding(body, callee);
        ta_call_intrinsic(body, TA_INTRINSIC_SUPER_CONSTRUCTOR);
        expression->operators[expression->count++] = (ta_operator){.kind = TA_CONSTRUCT_CALL,
            .base = expression->depth, .opcode = (uint8_t)body->program->arity,
            .value_type = TA_DYNAMIC, .has_object = true};
        return true;
    }
    if (token.class_end) return ta_class_start(reader, body, expression);
    if (token.closure) {
        if (!ta_emit_closure(reader, body, token.closure)) return false;
        expression->types[expression->depth++] = TA_FUNCTION;
        expression->wants_operand = false;
        return true;
    }
    if (ta_take(reader, "typeof")) {
        if (ta_typeof_reference(reader, body, expression)) return true;
        expression->operators[expression->count++] = (ta_operator){.kind = TA_TYPEOF, .precedence = 11};
        return true;
    }
    ta_token constructor = token;
    if (ta_is(token, "new") && reader->position + 1 < reader->source->count)
        constructor = reader->source->tokens[reader->position + 1];
    bool direct_new = ta_is(token, "new") && !ta_module_name(body->program, reader->source_index, constructor.text) &&
        !ta_local(body, constructor.text) && ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX;
    if (direct_new && reader->position + 2 < reader->source->count) {
        ta_token next = reader->source->tokens[reader->position + 2];
        direct_new = !ta_is(next, ".") && !ta_is(next, "[");
    }
    if (ta_is(constructor, "RegExp") && !ta_local(body, constructor.text) &&
        ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX &&
        reader->position + 2 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], ".") &&
        ta_is(reader->source->tokens[reader->position + 2], "prototype")) {
        reader->position += 3;
        ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_PROTOTYPE);
        expression->types[expression->depth++] = TA_RECORD;
        expression->wants_operand = false;
        return true;
    }
    if (body->library && ta_is(constructor, "Array") && !ta_local(body, constructor.text) &&
        ta_callable(body->program, reader->source_index, constructor.text) == UINT32_MAX)
        return ta_array_factory(reader, body, expression);
    if (ta_take(reader, "new")) {
        ta_token name = ta_peek(reader);
        if (direct_new && ta_is(name, "WeakRef")) {
            ++reader->position;
            if (!ta_collection_types(reader, false)) return false;
            if (ta_take(reader, "(")) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = expression->depth,
                    .function = TA_INTRINSIC_WEAK_REF_NEW, .opcode = 1, .value_type = TA_WEAK_REF};
            } else {
                ta_box_value(body, TA_VOID);
                ta_call_intrinsic(body, TA_INTRINSIC_WEAK_REF_NEW);
                expression->types[expression->depth++] = TA_WEAK_REF;
                expression->wants_operand = false;
            }
            return true;
        }
        bool weak = ta_is(name, "WeakMap") || ta_is(name, "WeakSet");
        bool map = ta_is(name, "Map") || ta_is(name, "WeakMap");
        if (!direct_new || (!weak && !map && !ta_is(name, "Set"))) {
            expression->operators[expression->count++] = (ta_operator){.kind = TA_NEW_TARGET, .base = expression->depth};
            return true;
        }
        ++reader->position;
        if (!ta_collection_types(reader, map)) return false;
        uint8_t kind = map ? TA_MAP : TA_SET;
        uint8_t make = map ? TA_INTRINSIC_MAP_NEW : TA_INTRINSIC_SET_NEW;
        if (weak) {
            kind = map ? TA_WEAK_MAP : TA_WEAK_SET;
            make = map ? TA_INTRINSIC_WEAK_MAP_NEW : TA_INTRINSIC_WEAK_SET_NEW;
        }
        if (ta_take(reader, "(")) {
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_COLLECTION_CONSTRUCTOR, .base = expression->depth, .function = make, .value_type = kind};
        } else {
            ta_call_intrinsic(body, make);
            expression->types[expression->depth++] = kind;
            expression->wants_operand = false;
        }
        return true;
    }
    if (body->original_intrinsics && !ta_pending_construct(expression) && (ta_is(token, "Boolean") || ta_is(token, "Number") || ta_is(token, "BigInt") || ta_is(token, "String")) &&
        reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], "(") &&
        !ta_local(body, token.text) && !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX)
        return ta_read_builtin(reader, body, expression);
    if (body->original_intrinsics && ta_is(token, "Math") && !ta_local(body, token.text) &&
        !ta_module_name(body->program, reader->source_index, token.text) &&
        ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX &&
        reader->source->count - reader->position >= 4 &&
        ta_is(reader->source->tokens[reader->position + 1], ".") && ta_is(reader->source->tokens[reader->position + 3], "(")) {
        unsigned method = ta_math_method(reader->source->tokens[reader->position + 2]);
        if (method < sizeof ta_math_methods / sizeof ta_math_methods[0]) {
            expression->operators[expression->count++] = (ta_operator){.kind = TA_MATH_CALL,
                .base = expression->depth, .function = method};
            reader->position += 4;
            return true;
        }
    }
    if (token.kind == TA_LITERAL_STRING) {
        if (!ta_emit_string(reader, body, token)) return false;
        expression->types[expression->depth++] = TA_STRING;
        expression->wants_operand = false;
    } else if (ta_bigint_token(token)) {
        if (!ta_emit_bigint(reader, body, token.text)) return false;
        expression->types[expression->depth++] = TA_BIGINT;
        expression->wants_operand = false;
    } else if (token.kind == TA_LITERAL_NUMBER) {
        double value;
        if (!ta_parse_number(token.text, TA_NUMBER_SOURCE, &value)) return ta_error(reader, "invalid numeric literal");
        ta_write_byte(&body->writer, TA_OP_F64_CONST);
        ta_write_double(&body->writer, value);
        expression->types[expression->depth++] = TA_NUMBER;
        expression->wants_operand = false;
    } else if (ta_is(token, "true") || ta_is(token, "false") || ta_is(token, "null")) {
        ta_write_byte(&body->writer, TA_OP_I32_CONST);
        ta_write_signed(&body->writer, ta_is(token, "true"));
        expression->types[expression->depth++] = ta_is(token, "null") ? TA_NULL : TA_BOOLEAN;
        expression->wants_operand = false;
    } else if (ta_is(token, "yield")) {
        if (!body->function->generator || (expression->count != 0 &&
            expression->operators[expression->count - 1].kind >= TA_UNARY &&
            expression->operators[expression->count - 1].kind != TA_ALTERNATE))
            return ta_error(reader, "yield must start a generator expression");
        ++reader->position;
        if (ta_line_break(reader) || ta_is(ta_peek(reader), ";") || ta_is(ta_peek(reader), "}"))
            return ta_error(reader, "yield needs a number on the same line");
        --reader->position;
        if (body->cleanup != NULL) {
            ta_write_byte(&body->writer, TA_OP_BLOCK);
            ta_write_byte(&body->writer, TA_NUMBER);
            ++body->labels;
        }
        expression->operators[expression->count++] = (ta_operator){.kind = TA_YIELD_EXPRESSION};
    } else if (ta_is(token, "-") || ta_is(token, "~") || ta_is(token, "!") || ta_is(token, "+") || ta_is(token, "void") || ta_is(token, "(")) {
        expression->operators[expression->count++] = (ta_operator){
            .kind = ta_is(token, "(") ? TA_GROUP : ta_is(token, "void") ? TA_VOID_EXPRESSION :
                ta_is(token, "+") ? TA_NUMERIC_PLUS : TA_UNARY,
            .opcode = ta_is(token, "!") ? TA_OP_I32_EQZ : ta_is(token, "~") ? TA_BITWISE_NOT : TA_OP_F64_NEG,
            .precedence = 11, .base = expression->depth,
        };
    } else if (token.kind == TA_LITERAL_REGEX) {
        if (body->program->regex_objects) {
            ta_regex_request request;
            if (!ta_regex_literal(token.text, &request)) return ta_error(reader, "unsupported regexp flags");
            ta_compiled_pattern *pattern = ta_pattern_at(body->program, request);
            if (!pattern) return ta_error(reader, "missing compiled regexp");
            ++reader->position;
            ta_integer(&body->writer, pattern->descriptor);
            ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_NEW);
            expression->types[expression->depth++] = TA_RECORD;
            expression->wants_operand = false;
            return true;
        }
        return ta_match_argument(reader, body, expression);
    } else if ((ta_is(token, "Date") || ta_is(token, "JSON") ||
                ta_is(token, "Reflect")) &&
               ta_local(body, token.text) == NULL &&
               ta_callable(body->program, reader->source_index, token.text) == UINT32_MAX) {
        return ta_read_builtin(reader, body, expression);
    } else if (token.kind == TA_WORD && token.text.length != 0) {
        ta_binding *local = ta_local(body, token.text);
        if (local != NULL) {
            if (local->worker) {
                if (ta_pending_construct(expression) || reader->position + 1 >= reader->source->count ||
                    !ta_is(reader->source->tokens[reader->position + 1], "(")) {
                    body->retry_private = true;
                    return false;
                }
                expression->operators[expression->count++] = (ta_operator){.kind = TA_PRIVATE_CALL,
                    .base = expression->depth, .function = local->worker - 1u, .saved_slot = local->slot,
                    .code_start = body->writer.output->length};
                reader->position += 2;
                return true;
            }
            if (local->targets.first && reader->position + 1 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 1], "(")) {
                expression->operators[expression->count++] = (ta_operator){.kind = TA_FUNCTION_CALL,
                    .base = expression->depth, .function = local->targets.first - 1u, .targets = local->targets,
                    .saved_slot = local->slot, .code_start = body->writer.output->length};
                reader->position += 2;
                return true;
            }
            if (local->shape || local->host_layout || local->global) {
                expression->host_layout = local->global ? ta_host_layout(reader, (ta_bytes){0}, local->name) : local->host_layout;
                expression->shape = local->shape;
                expression->shape_field = reader->position + 2;
            }
            ta_get_binding(body, local);
            expression->types[expression->depth++] = local->type;
            expression->wants_operand = false;
        } else {
            uint32_t function = ta_callable(body->program, reader->source_index, token.text);
            if (function == UINT32_MAX) {
                uint8_t type = TA_NUMBER;
                if (ta_is(token, "NaN")) ta_number_constant(&body->writer, ta_binary64_nan());
                else if (ta_is(token, "Infinity")) ta_number_constant(&body->writer, ta_binary64_infinity());
                else if (ta_is(token, "undefined")) type = TA_VOID;
                else if (ta_is(token, "this")) { ta_box_value(body, TA_VOID); type = TA_DYNAMIC; }
                else {
                    if (!token.identifier) return ta_error(reader, "unsupported expression");
                    if (ta_global_type(token) >= 0 && !ta_is(token, "globalThis"))
                        return ta_error(reader, "first-class access to this global is not implemented");
                    if (!ta_global_read(reader, body, token, true)) return false;
                    expression->shape = NULL;
                    expression->host_layout = ta_host_layout(reader, (ta_bytes){0}, token.text);
                    expression->shape_field = reader->position + 2;
                    type = TA_DYNAMIC;
                }
                expression->types[expression->depth++] = type;
                expression->wants_operand = false;
                ++reader->position;
                return true;
            }
            ++reader->position;
            if (body->program->functions[function].arguments_main ||
                body->program->functions[function].generator)
                return ta_error(reader, "this entry point is called only by the embedder");
            if (ta_pending_construct(expression) || !ta_is(ta_peek(reader), "(") || body->generic_source) {
                body->program->addressed[function] = true;
                ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + function);
                expression->types[expression->depth++] = TA_FUNCTION;
                expression->wants_operand = false;
                return true;
            }
            expression->operators[expression->count++] = (ta_operator){
                .kind = TA_FUNCTION_CALL, .base = expression->depth, .function = function,
                .code_start = body->writer.output->length,
            };
        }
    } else {
        return ta_error(reader, "expected a scalar expression");
    }
    ++reader->position;
    return true;
}

/* Inline only straight-line scalar leaves. Each actual argument is evaluated
 * once before the copied body, and its temporary is visible only to the copy. */
static bool ta_leaf_expression(const ta_function *function)
{
    size_t position = 0;
    ta_bytes code = function->code;
    if (function->local_count != 0 || function->result_type == TA_VOID ||
        code.length < 4 || code.length > 32 ||
        code.data[code.length - 3] != TA_OP_RETURN ||
        code.data[code.length - 2] != TA_OP_UNREACHABLE ||
        code.data[code.length - 1] != TA_OP_END) return false;
    size_t end = code.length - 3;
    while (position < end) {
        uint8_t opcode = code.data[position++];
        if (opcode == TA_OP_LOCAL_GET) {
            if (position == end || code.data[position++] >= function->parameter_count) return false;
        } else if (opcode == TA_OP_F64_CONST) {
            if (end - position < 8) return false;
            position += 8;
        } else if (opcode == TA_OP_I32_CONST) {
            if (position == end || code.data[position++] > 1) return false;
        } else if (opcode != TA_OP_I32_EQZ && opcode != TA_OP_F64_NEG &&
                   !(opcode >= TA_OP_F64_ADD && opcode <= TA_OP_F64_DIV) &&
                   !(opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE)) return false;
    }
    return true;
}

typedef struct { uint32_t slots[TA_MAX_PARAMETERS]; uint32_t count; } ta_arguments;

static bool ta_local_arguments(ta_bytes code, ta_arguments *arguments)
{
    size_t position = 0;
    for (uint32_t index = 0; index < arguments->count; ++index) {
        if (code.length - position < 2 || code.data[position++] != TA_OP_LOCAL_GET ||
            code.data[position] >= TA_MAX_LOCALS)
            return false;
        arguments->slots[index] = code.data[position++];
    }
    return position == code.length;
}

/* Small scalar helpers can run in the caller's frame. Their explicit
 * returns become branches to the end of one Wasm block with a result. */
typedef enum { TA_NO_INLINE, TA_FALLTHROUGH, TA_RETURN_BLOCK } ta_inline_exit;

static ta_inline_exit ta_inline_branch_body(const ta_function *function, uint32_t first_writable)
{
    ta_bytes code = function->code;
    if (function->result_type == TA_VOID || function->result_type == TA_BIGINT || function->result_type == TA_NULL ||
        code.length < 4 || code.length > 192 ||
        code.data[code.length - 2] != TA_OP_UNREACHABLE || code.data[code.length - 1] != TA_OP_END)
        return TA_NO_INLINE;
    ta_inline_exit exit = code.data[code.length - 3] == TA_OP_RETURN ? TA_FALLTHROUGH : TA_RETURN_BLOCK;
    size_t position = 0;
    size_t end = code.length - 1;
    while (position < end) {
        uint8_t opcode = code.data[position++];
        switch (opcode) {
            case TA_OP_LOCAL_GET: case TA_OP_LOCAL_SET:
                if (position == end) return TA_NO_INLINE;
                uint32_t slot = code.data[position++];
                if (slot >= function->parameter_count + function->local_count ||
                    (opcode == TA_OP_LOCAL_SET && slot < first_writable)) return TA_NO_INLINE;
                break;
            case TA_OP_F64_CONST: if (end - position < 8) return TA_NO_INLINE; position += 8; break;
            case TA_OP_I32_CONST: if (position == end || code.data[position++] > 1) return TA_NO_INLINE; break;
            case TA_OP_BLOCK: case TA_OP_IF:
                if (position == end) return TA_NO_INLINE;
                uint8_t type = code.data[position++];
                if (type != TA_VOID && type != TA_BOOLEAN && type != TA_NUMBER) return TA_NO_INLINE;
                break;
            case TA_OP_RETURN:
                if (position != code.length - 2) exit = TA_RETURN_BLOCK;
                break;
            case TA_OP_ELSE: case TA_OP_END: case TA_OP_UNREACHABLE:
            case TA_OP_I32_EQZ: case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_DROP: case TA_OP_F64_NEG:
            case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
            case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_GT:
            case TA_OP_F64_LE: case TA_OP_F64_GE: break;
            default: return TA_NO_INLINE;
        }
    }
    return exit;
}

typedef struct {
    const ta_arguments *arguments;
    uint32_t first_local;
    bool branch_body;
} ta_inline_frame;

static void ta_copy_inline_body(ta_writer *writer, const ta_function *callee, ta_inline_frame frame)
{
    uint32_t depth = 0;
    if (frame.branch_body) {
        ta_write_byte(writer, TA_OP_BLOCK);
        ta_write_byte(writer, ta_wasm_type(callee->result_type));
    }
    size_t position = 0;
    size_t end = callee->code.length - (frame.branch_body ? 1u : 3u);
    while (position < end) {
        uint8_t opcode = callee->code.data[position++];
        if (opcode == TA_OP_LOCAL_GET || opcode == TA_OP_LOCAL_SET) {
            uint32_t slot = callee->code.data[position++];
            uint32_t replacement = slot < callee->parameter_count ? frame.arguments->slots[slot] :
                frame.first_local + slot - callee->parameter_count;
            ta_index_instruction(writer, opcode, replacement);
        } else if (opcode == TA_OP_RETURN) {
            ta_index_instruction(writer, TA_OP_BR, depth);
        } else {
            ta_write_byte(writer, opcode);
            size_t literal = 0;
            if (opcode == TA_OP_F64_CONST) literal = 8;
            else if (opcode == TA_OP_I32_CONST) literal = 1;
            else if (opcode == TA_OP_BLOCK || opcode == TA_OP_IF) {
                literal = 1;
                ++depth;
            } else if (opcode == TA_OP_END) {
                --depth;
            }
            ta_write(writer, (ta_bytes){callee->code.data + position, literal});
            position += literal;
        }
    }
    if (frame.branch_body) ta_write_byte(writer, TA_OP_END);
}

static void ta_call_scalar(ta_body *body, uint32_t index, size_t start)
{
    const ta_function *callee = &body->program->functions[index];
    ta_function *caller = body->function;
    uint32_t count = callee->parameter_count;
    uint32_t base = caller->parameter_count + caller->local_count;
    ta_arguments arguments = {.count = count};
    ta_buffer *output = body->writer.output;
    bool locals = ta_local_arguments((ta_bytes){output->data + start, output->length - start}, &arguments);
    uint32_t needed = callee->local_count + (locals ? 0u : count);
    bool leaf = ta_leaf_expression(callee);
    ta_inline_exit exit = leaf ? TA_FALLTHROUGH : ta_inline_branch_body(callee, count);
    if (callee == caller || needed > TA_MAX_LOCALS - base || !exit) {
        ta_call_definition(body, index);
        return;
    }
    if (locals) {
        /* The helper reads but does not write parameters. */
        output->length = start;
    } else {
        for (uint32_t parameter = 0; parameter < count; ++parameter) {
            arguments.slots[parameter] = base + parameter;
            caller->local_types[caller->local_count++] = callee->parameter_types[parameter];
        }
        for (uint32_t parameter = count; parameter != 0;)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, base + --parameter);
    }
    uint32_t first_local = caller->parameter_count + caller->local_count;
    for (uint32_t local = 0; local < callee->local_count; ++local)
        caller->local_types[caller->local_count++] = callee->local_types[local];
    ta_copy_inline_body(&body->writer, callee, (ta_inline_frame){&arguments, first_local, exit == TA_RETURN_BLOCK});
}

static bool ta_builtin_member(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    uint8_t receiver = expression->types[expression->depth - 1];
    size_t i = 0, count = sizeof ta_builtin_members / sizeof ta_builtin_members[0];
    while (i < count && (ta_builtin_members[i].owner != receiver ||
                         !ta_is(ta_peek(reader), ta_builtin_members[i].name))) ++i;
    if (i == count) return ta_error(reader, "unsupported built-in member");
    ++reader->position;
    uint8_t method = ta_builtin_members[i].intrinsic, result = ta_builtin_members[i].result;
    if (method == TA_INTRINSIC_MAP_SIZE || method == TA_INTRINSIC_SET_SIZE) {
        ta_call_intrinsic(body, method);
        ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
        expression->types[expression->depth - 1] = TA_NUMBER;
        return true;
    }
    if (!ta_expect(reader, "(")) return false;
    expression->operators[expression->count++] = (ta_operator){.kind = TA_COLLECTION_CALL,
        .base = expression->depth, .function = method, .value_type = result};
    expression->wants_operand = true;
    return true;
}

/* Tagged-key methods evaluate all supplied arguments, pad missing values
 * with undefined, and discard excess values after evaluation. */
static int ta_collection_arity(uint32_t method)
{
    if (method == TA_INTRINSIC_MAP_SET || method == TA_INTRINSIC_WEAK_MAP_SET) return 2;
    if (method == TA_INTRINSIC_MAP_CLEAR) return 0;
    if ((method >= TA_INTRINSIC_MAP_GET && method <= TA_INTRINSIC_MAP_DELETE) ||
        (method >= TA_INTRINSIC_WEAK_MAP_GET && method <= TA_INTRINSIC_WEAK_SET_DELETE)) return 1;
    return -1;
}

static bool ta_collection_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    ta_writer *writer = &body->writer;
    ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected Set method argument");
    uint8_t type = expression->types[--expression->depth];
    int needed = ta_collection_arity(call->function);
    if (call->kind == TA_COLLECTION_CALL && needed >= 0) {
        if (call->commas < (unsigned)needed) ta_box_value(body, type);
        else if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    } else if (call->commas != 0 || call->function == TA_INTRINSIC_SET_CLEAR) {
        if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    } else if (call->kind == TA_COLLECTION_CONSTRUCTOR) {
        if (ta_weak_collection_type(call->value_type) && type != TA_NULL && type != TA_VOID) {
            ta_box_value(body, type);
            call->opcode = TA_ITER_OPTIONAL;
        } else if (type == TA_ARRAY) call->function = call->value_type == TA_MAP ? TA_INTRINSIC_MAP_FROM_ARRAY : TA_INTRINSIC_SET_FROM_ARRAY;
        else if (type == TA_MAP && call->value_type == TA_MAP) call->function = TA_INTRINSIC_MAP_FROM_MAP;
        else if (type == TA_SET && call->value_type == TA_SET) call->function = TA_INTRINSIC_SET_FROM_SET;
        else if (type == TA_STRING && call->value_type == TA_SET) call->function = TA_INTRINSIC_SET_FROM_STRING;
        else if (type == TA_ITERATOR || type == TA_DYNAMIC || ta_collection_type(type) || type == TA_STRING) {
            ta_box_value(body, type);
            call->opcode = TA_ITER_OPTIONAL;
        } else if (type == TA_NULL) ta_write_byte(writer, TA_OP_DROP);
        else if (type != TA_VOID) return ta_error(reader, "unsupported collection iterable");
    } else if (type == TA_DYNAMIC) {
        call->function = call->function == TA_INTRINSIC_SET_ADD ? TA_INTRINSIC_SET_ADD_VALUE :
            call->function == TA_INTRINSIC_SET_HAS ? TA_INTRINSIC_SET_HAS_VALUE : TA_INTRINSIC_SET_DELETE_VALUE;
    } else {
        if (type == TA_VOID) ta_number_constant(writer, 0);
        else if (type != TA_NUMBER) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        ta_integer(writer, type);
    }
    return true;
}

/* These predicates never call ToNumber. The input type can decide the
 * result even when evaluating the input expression has side effects. */
static bool ta_number_argument(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    const ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected Number predicate argument");
    uint8_t type = expression->types[--expression->depth];
    ta_writer *writer = &body->writer;
    if (call->commas == 0 && type == TA_DYNAMIC) {
        ta_integer(writer, call->function);
        ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMBER_PREDICATE);
        return true;
    }
    if (call->commas != 0 || type != TA_NUMBER) {
        if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
        if (call->commas == 0) ta_integer(writer, 0);
        return true;
    }
    if (call->function == TA_NUMBER_ISFINITE || call->function == TA_NUMBER_ISNAN) {
        ta_write_byte(writer, TA_OP_F64_ABS);
        bool nan = call->function == TA_NUMBER_ISNAN;
        ta_number_constant(writer, nan ? ta_binary64_infinity() : 0x1.fffffffffffffp+1023);
        ta_write_byte(writer, TA_OP_F64_LE);
        if (nan) ta_write_byte(writer, TA_OP_I32_EQZ);
    } else {
        uint32_t slot = ta_scratch_slot(body, TA_NUMBER);
        if (slot == UINT32_MAX) return ta_error(reader, "expression exceeds local limit");
        ta_index_instruction(writer, TA_OP_LOCAL_TEE, slot);
        ta_index_instruction(writer, TA_OP_LOCAL_GET, slot);
        ta_write_byte(writer, TA_OP_F64_TRUNC);
        /* x - trunc(x) is zero for integers, and NaN for either infinity. */
        ta_write_byte(writer, TA_OP_F64_SUB);
        ta_number_constant(writer, 0);
        ta_write_byte(writer, TA_OP_F64_EQ);
        if (call->function == TA_NUMBER_ISSAFEINTEGER) {
            ta_index_instruction(writer, TA_OP_LOCAL_GET, slot);
            ta_write_byte(writer, TA_OP_F64_ABS);
            ta_number_constant(writer, 0x1.fffffffffffffp+52);
            ta_write_byte(writer, TA_OP_F64_LE);
            ta_write_byte(writer, TA_OP_I32_AND);
        }
    }
    return true;
}

static bool ta_conversion_argument(ta_reader *reader, ta_writer *writer, ta_expression *expression)
{
    ta_operator *call = &expression->operators[expression->count - 1];
    if (expression->depth != call->base + 1) return ta_error(reader, "expected conversion argument");
    uint8_t type = expression->types[--expression->depth];
    if (call->commas == 0) call->value_type = type;
    else if (type != TA_VOID) ta_write_byte(writer, TA_OP_DROP);
    return true;
}

/* Conversions happen after every argument expression has run. The first
 * value stays on the WASM stack across evaluation of unused arguments. */
static bool ta_convert_value(ta_reader *reader, ta_body *body, const ta_operator *call)
{
    uint8_t input = call->value_type;
    ta_writer *writer = &body->writer;
    if (call->function == TA_DYNAMIC) {
        ta_emit_box_object(body, input, call->opcode);
    } else if (call->function == TA_STRING) {
        if (input == 0) ta_integer(writer, (uint32_t)INT32_MIN);
        else if (input != TA_STRING) {
            ta_box_value(body, input);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
        }
    } else if (call->function == TA_BOOLEAN) {
        if (!ta_truth(reader, body, input == 0 ? TA_VOID : input)) return false;
        ta_write_byte(writer, TA_OP_I32_EQZ);
        ta_write_byte(writer, TA_OP_I32_EQZ);
    } else if (call->function == TA_NUMBER) {
        if (ta_object_type(input) || input == TA_SYMBOL) ta_box_value(body, input);
        if (input == TA_DYNAMIC || input == TA_SYMBOL || ta_object_type(input)) ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_NUMBER);
        else if (input == TA_BIGINT) ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_TO_NUMBER);
        else if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_TO_NUMBER);
        else if (input == TA_NULL || input == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
        else if (input == 0 || input == TA_VOID) ta_number_constant(writer, input == 0 ? 0 : ta_binary64_nan());
        else if (input != TA_NUMBER) return ta_error(reader, "unsupported Number conversion");
    } else if (input != TA_BIGINT) {
        if (input == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_FROM_STRING);
        else if (input == TA_NUMBER || input == TA_BOOLEAN) {
            if (input == TA_BOOLEAN) ta_write_byte(writer, TA_OP_F64_CONVERT_I32_S);
            ta_call_intrinsic(body, TA_INTRINSIC_BIGINT_FROM_NUMBER);
        } else {
            ta_box_value(body, input == 0 ? TA_VOID : input);
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_BIGINT);
        }
    }
    return true;
}

static void ta_call_argument(ta_body *body, ta_expression *expr, const ta_operator *call)
{
    const ta_function *callee = &body->program->functions[call->function];
    if (call->commas >= callee->parameter_count || expr->depth != call->base + call->commas + 1) return;
    if (callee->parameter_types[call->commas] == TA_DYNAMIC) {
        uint8_t *type = &expr->types[expr->depth - 1];
        ta_box_value(body, *type);
        *type = TA_DYNAMIC;
    }
}

static bool ta_object_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected method argument");
    uint8_t type = expr->types[--expr->depth];
    if (call->kind == TA_CONCAT_CALL || call->commas < call->opcode) ta_box_value(body, type);
    else if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return true;
}

static bool ta_ignored_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    if (expr->depth != expr->operators[expr->count - 1].base + 1) return ta_error(reader, "expected method argument");
    if (expr->types[--expr->depth] != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return true;
}

static bool ta_array_argument(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *call = &expr->operators[expr->count - 1];
    if (expr->depth != call->base + 1) return ta_error(reader, "expected array method argument");
    uint8_t type = expr->types[--expr->depth];
    if (call->function == TA_INTRINSIC_ARRAY_IS_ARRAY && call->commas != 0) {
        if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    } else ta_box_value(body, type);
    return true;
}

static bool ta_argument_locals(ta_reader *reader, ta_body *body, uint32_t count)
{
    while (body->argument_slot_count < count) {
        ta_function *fn = body->function;
        uint32_t slot = fn->parameter_count + fn->local_count;
        if (slot >= TA_MAX_LOCALS) return ta_error(reader, "arguments exceed local limit");
        fn->local_types[fn->local_count++] = TA_DYNAMIC;
        body->argument_slots[body->argument_slot_count++] = (uint8_t)slot;
    }
    return true;
}

static bool ta_finish_math(ta_reader *reader, ta_body *body, const ta_operator *call, unsigned argc)
{
    uint8_t kind = ta_math_methods[call->function].kind;
    uint8_t opcode = ta_math_methods[call->function].opcode;
    if (kind == TA_MATH_HOST) {
        ta_call_intrinsic(body, TA_INTRINSIC_RANDOM_NEXT);
    } else if (!argc && kind != TA_MATH_WORD) {
        double identity = opcode == TA_OP_F64_MIN ? ta_binary64_infinity() :
            opcode == TA_OP_F64_MAX ? -ta_binary64_infinity() : ta_binary64_nan();
        ta_number_constant(&body->writer, identity);
    } else if (call->saved_slot) {
        unsigned pending = call->saved_slot;
        if (!ta_argument_locals(reader, body, pending - 1)) return false;
        for (unsigned i = pending - 1; i; --i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        for (unsigned i = 0; i < pending; ++i) {
            if (i) {
                unsigned slot = body->argument_slots[i - 1];
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
                ta_box_value(body, TA_VOID);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
            }
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
            ta_lower_math_operand(body, kind, opcode, i || argc > pending);
        }
    }
    if (kind == TA_MATH_WORD) {
        unsigned arity = opcode == TA_OP_I32_MUL ? 2u : 1u;
        for (unsigned i = argc; i < arity; ++i) ta_integer(&body->writer, 0);
        ta_write_byte(&body->writer, opcode);
        ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
    }
    return true;
}

/* Once all argument expressions finish, save the tail in frame locals,
 * then append left to right. Calls of any arity share these slots, since
 * no user code runs during the append. A one-element constructor needs no spill. */
static bool ta_finish_array_call(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator call = expr->operators[expr->count - 1];
    unsigned count = call.commas + (expr->wants_operand ? 0u : 1u);
    if (!expr->wants_operand && !ta_array_argument(reader, body, expr)) return false;
    if (call.function == TA_INTRINSIC_ARRAY_IS_ARRAY) {
        if (count == 0) ta_box_value(body, TA_VOID);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_IS_ARRAY);
    } else if (call.function == TA_INTRINSIC_ARRAY_SINGLE && count == 1) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_SINGLE);
    else {
        unsigned tail = count > 0 ? count - 1 : 0;
        if (!ta_argument_locals(reader, body, tail)) return false;
        for (unsigned i = tail; i > 0; --i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        for (unsigned i = 0; i < count; ++i) {
            if (i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i - 1]);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        }
    }
    expr->types[expr->depth++] = call.value_type;
    return true;
}

/* Keep general collection construction interruptible at every element.
 * Explicit iterator results are unobservable here, so read the cursor's
 * current value directly. */
static void ta_loop_iterator_value(ta_body *body, uint32_t cursor, uint32_t value)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cursor);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_STEP);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(0)); /* End is distinct from a yielded undefined. */
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_index_instruction(&body->writer, TA_OP_BR_IF, 1);
}

static bool ta_collect_iterable(ta_reader *reader, ta_body *body, uint8_t kind)
{
    ta_function *fn = body->function;
    unsigned cursor = fn->parameter_count + fn->local_count, collection = cursor + 1;
    unsigned value = collection + 1;
    if (value >= TA_MAX_LOCALS) return ta_error(reader, "collection exceeds local limit");
    fn->local_types[fn->local_count++] = TA_ITERATOR;
    fn->local_types[fn->local_count++] = kind;
    fn->local_types[fn->local_count++] = TA_DYNAMIC;
    ta_integer(&body->writer, TA_ITER_OPTIONAL);
    ta_call_intrinsic(body, TA_INTRINSIC_ITER_MAKE);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cursor);
    uint8_t make = kind == TA_MAP ? TA_INTRINSIC_MAP_NEW : TA_INTRINSIC_SET_NEW;
    uint8_t consume = kind == TA_MAP ? TA_INTRINSIC_MAP_CONSUME : TA_INTRINSIC_SET_CONSUME;
    if (ta_weak_collection_type(kind)) {
        make = kind == TA_WEAK_MAP ? TA_INTRINSIC_WEAK_MAP_NEW : TA_INTRINSIC_WEAK_SET_NEW;
        consume = kind == TA_WEAK_MAP ? TA_INTRINSIC_WEAK_MAP_CONSUME : TA_INTRINSIC_WEAK_SET_CONSUME;
    }
    ta_call_intrinsic(body, make);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, collection);
    ta_write_byte(&body->writer, TA_OP_BLOCK);
    ta_write_byte(&body->writer, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_LOOP);
    ta_write_byte(&body->writer, TA_VOID);
    ta_loop_iterator_value(body, cursor, value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, collection);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, value);
    ta_call_intrinsic(body, consume);
    ta_index_instruction(&body->writer, TA_OP_BR, 0);
    ta_write_byte(&body->writer, TA_OP_END);
    ta_write_byte(&body->writer, TA_OP_END);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, collection);
    return true;
}

/* A known target can also receive missing, extra or differently typed
 * arguments. Move already-evaluated operands into its generic call frame. */
static bool ta_general_arguments(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator call = expr->operators[expr->count];
    uint32_t count = expr->depth - call.base;
    if (count > body->program->arity) return ta_error(reader, "argument count exceeds image frame width");
    uint32_t kept = count;
    if (!ta_argument_locals(reader, body, kept)) return false;
    for (uint32_t i = count; i > 0; --i) {
        uint8_t type = expr->types[call.base + i - 1];
        if (i <= kept) {
            ta_box_value(body, type);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
        } else if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    }
    body->program->addressed[call.function] = true;
    ta_box_value(body, TA_VOID);
    if (call.targets.first) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, call.saved_slot);
    else ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + call.function);
    ta_box_value(body, TA_FUNCTION);
    for (uint32_t i = 0; i < body->program->arity; ++i) {
        if (i < kept) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        else ta_box_value(body, TA_VOID);
    }
    ta_integer(&body->writer, count);
    ta_call_definition(body, TA_MAX_FUNCTIONS);
    expr->depth = call.base;
    expr->types[expr->depth++] = TA_DYNAMIC;
    return true;
}

/* A finite, immutable target set lets both arms use their ordinary entry
 * points. Spill complex argument expressions once before selecting an arm. */
static bool ta_selected_call(ta_body *body, const ta_operator *call)
{
    uint32_t first = call->targets.first - 1u, second = call->targets.second - 1u;
    if (first == second) {
        ta_call_scalar(body, first, call->code_start);
        return true;
    }
    const ta_function *fn = &body->program->functions[first];
    ta_arguments args = {.count = fn->parameter_count};
    ta_buffer *code = body->writer.output;
    if (ta_local_arguments((ta_bytes){code->data + call->code_start, code->length - call->code_start}, &args)) {
        code->length = call->code_start;
    } else {
        ta_function *caller = body->function;
        if (args.count > TA_MAX_LOCALS - caller->parameter_count - caller->local_count) return false;
        for (uint32_t i = args.count; i > 0; --i) {
            uint32_t slot = caller->parameter_count + caller->local_count;
            caller->local_types[caller->local_count++] = fn->parameter_types[i - 1];
            args.slots[i - 1] = slot;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
        }
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, call->saved_slot);
    ta_integer(&body->writer, TA_FIRST_GUEST_SLOT + first);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, ta_wasm_type(fn->result_type));
    for (unsigned arm = 0; arm < 2; ++arm) {
        if (arm) ta_write_byte(&body->writer, TA_OP_ELSE);
        size_t start = code->length;
        for (uint32_t i = 0; i < args.count; ++i)
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, args.slots[i]);
        ta_call_scalar(body, arm ? second : first, start);
    }
    ta_write_byte(&body->writer, TA_OP_END);
    return true;
}

/* Copy evaluated parameters into fresh slots. Writes to captured parameters
 * address the environment slots directly, including across early returns. */
static bool ta_private_call(ta_body *body, ta_expression *expr, ta_operator call)
{
    const ta_private_worker *worker = body->program->workers[call.function];
    const ta_function *fn = &worker->code;
    uint32_t count = expr->depth - call.base;
    ta_function *caller = body->function;
    uint32_t first = caller->parameter_count + caller->local_count;
    if (count != worker->arguments || count + fn->local_count > TA_MAX_LOCALS - first) return false;
    for (uint32_t i = 0; i < count; ++i)
        if (expr->types[call.base + i] != TA_NUMBER) return false;
    ta_arguments args = {.count = count};
    ta_buffer *output = body->writer.output;
    bool locals = ta_inline_branch_body(fn, count) && ta_local_arguments(
        (ta_bytes){output->data + call.code_start, output->length - call.code_start}, &args);
    if (locals) output->length = call.code_start;
    else {
        for (uint32_t i = 0; i < count; ++i) {
            args.slots[i] = first + i;
            caller->local_types[caller->local_count++] = TA_NUMBER;
        }
        for (uint32_t i = count; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, first + i - 1);
        first += count;
    }
    args.count = fn->parameter_count;
    for (uint32_t i = 0; i < worker->captures; ++i) args.slots[count + i] = call.saved_slot + i;
    for (uint32_t i = 0; i < fn->local_count; ++i) caller->local_types[caller->local_count++] = fn->local_types[i];
    ta_copy_inline_body(&body->writer, fn, (ta_inline_frame){&args, first, ta_inline_branch_body(fn, 0) == TA_RETURN_BLOCK});
    expr->depth = call.base;
    expr->types[expr->depth++] = fn->result_type;
    return true;
}

/* The method was resolved before evaluating its arguments. Dispatch an
 * override with the original receiver and arguments, or enter the linked
 * library body with an explicit distinction between missing and undefined. */
static bool ta_open_method_dispatch(ta_reader *reader, ta_body *body, uint32_t count)
{
    if (!ta_argument_locals(reader, body, count)) return false;
    const uint8_t *slots = body->argument_slots;
    for (uint32_t i = count; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[1]);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(0));
    ta_write_byte(&body->writer, TA_OP_I64_EQ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_write_byte(&body->writer, TA_I64);
    return true;
}

static void ta_close_method_dispatch(ta_body *body, uint32_t kept, uint32_t argc)
{
    ta_write_byte(&body->writer, TA_OP_ELSE);
    for (uint32_t i = 0; i < body->program->arity + 2; ++i) {
        if (i < kept) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        else ta_box_value(body, TA_VOID);
    }
    ta_integer(&body->writer, argc);
    ta_call_definition(body, TA_MAX_FUNCTIONS);
    ta_write_byte(&body->writer, TA_OP_END);
}

static bool ta_call_concat(ta_reader *reader, ta_body *body, uint32_t argc)
{
    if (!ta_open_method_dispatch(reader, body, argc + 2)) return false;
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
    for (uint32_t i = 0; i < argc + 2; ++i) {
        if (i == 1) continue; /* slot 1 is the method */
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_CONCAT_ITEM);
    }
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_CONCAT_FINISH);
    ta_box_value(body, TA_ARRAY);
    ta_close_method_dispatch(body, argc + 2, argc);
    return true;
}

static bool ta_call_checked_builtin(ta_reader *reader, ta_body *body, ta_operator call)
{
    unsigned argc = call.commas;
    if (!ta_open_method_dispatch(reader, body, argc + 2)) return false;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[0]);
    ta_call_intrinsic(body, TA_INTRINSIC_VALUE_TO_STRING);
    const unsigned signature = ta_intrinsics[call.function].type;
    for (unsigned i = 1; i < ta_signatures[signature].count; ++i) {
        if (i <= argc) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i + 1]);
        else ta_box_value(body, TA_VOID);
        if (ta_signatures[signature].arguments[i] == TA_NUMBER)
            ta_call_intrinsic(body, TA_INTRINSIC_VALUE_NUMERIC_PLUS);
    }
    ta_call_intrinsic(body, (uint8_t)call.function);
    ta_box_value(body, ta_native_methods[ta_intrinsics[call.function].native].result);
    ta_close_method_dispatch(body, argc + 2, argc);
    return true;
}

static bool ta_call_visitor(ta_reader *reader, ta_body *body, ta_operator call, uint32_t argc)
{
    uint32_t count = 2u + call.opcode;
    if (!ta_open_method_dispatch(reader, body, count)) return false;
    const uint8_t *slots = body->argument_slots;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_UNPACK);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[2]);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[3]);
    ta_integer(&body->writer, argc >= 2);
    uint32_t reducer = 0;
    const ta_token *tokens = reader->source->tokens;
    if (ta_array_visitors[call.function].numeric && call.saved_slot + 1 < reader->source->count &&
        (ta_is(tokens[call.saved_slot + 1], ",") || ta_is(tokens[call.saved_slot + 1], ")")) &&
        !ta_local(body, tokens[call.saved_slot].text)) {
        uint32_t id = ta_callable(body->program, reader->source_index, tokens[call.saved_slot].text);
        if (id != UINT32_MAX) {
            const ta_function *fn = &body->program->functions[id];
            bool scalar = fn->parameter_count <= 3 && fn->result_type == TA_NUMBER;
            for (uint32_t i = 0; scalar && i < fn->parameter_count; ++i) scalar = fn->parameter_types[i] == TA_NUMBER;
            if (scalar && (ta_leaf_expression(fn) || ta_inline_branch_body(fn, fn->parameter_count))) reducer = id + 1;
        }
    }
    ta_call_definition(body, TA_MAX_FUNCTIONS + 1u + reducer * TA_ARRAY_VISITORS + call.function);
    ta_box_value(body, ta_array_visitors[call.function].result);
    ta_close_method_dispatch(body, count, argc);
    return true;
}

/* Generic frames consume at most the image's positional width. Ordinary
 * data properties beyond it have no observable read effects. */
static bool ta_apply_callback(ta_reader *reader, ta_body *body, bool construct, uint32_t argc)
{
    if (!ta_argument_locals(reader, body, 3)) return false;
    const uint8_t *slots = body->argument_slots;
    for (unsigned i = 3; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slots[i - 1]);
    uint32_t receiver = construct ? (argc >= 3 ? slots[2] : slots[0]) : slots[1];
    uint32_t list = construct ? slots[1] : slots[2];
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    ta_call_intrinsic(body, construct ? TA_INTRINSIC_REQUIRE_CONSTRUCTOR : TA_INTRINSIC_DISPATCH_SLOT);
    ta_write_byte(&body->writer, TA_OP_DROP);
    if (construct && argc >= 3) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
        ta_call_intrinsic(body, TA_INTRINSIC_REQUIRE_CONSTRUCTOR);
        ta_write_byte(&body->writer, TA_OP_DROP);
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, list);
    ta_integer(&body->writer, body->program->arity);
    ta_call_intrinsic(body, TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH);
    uint32_t length = ta_scratch_slot(body, TA_BOOLEAN);
    if (length == UINT32_MAX) return ta_error(reader, "argument list exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, length);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slots[0]);
    for (uint32_t i = 0; i < body->program->arity; ++i) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, length);
        ta_integer(&body->writer, i);
        ta_write_byte(&body->writer, TA_OP_I32_GT_S);
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_write_byte(&body->writer, TA_I64);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, list);
        ta_number_constant(&body->writer, i);
        ta_box_value(body, TA_NUMBER);
        ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
        ta_write_byte(&body->writer, TA_OP_ELSE);
        ta_box_value(body, TA_VOID);
        ta_write_byte(&body->writer, TA_OP_END);
    }
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, length);
    ta_call_definition(body, construct ? UINT32_MAX : TA_MAX_FUNCTIONS);
    return true;
}

static bool ta_close_expression(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (!ta_flush(reader, body, expression)) return false;
    if (expression->count == 0) return ta_error(reader, "unbalanced expression");
    ta_operator marker = expression->operators[expression->count - 1];
    if (marker.kind == TA_FUNCTION_CALL && !expression->wants_operand) ta_call_argument(body, expression, &marker);
    if (marker.kind == TA_ARRAY_LITERAL || marker.kind == TA_ARRAY_INDEX) return ta_error(reader, "expected closing bracket");
    if (marker.kind == TA_CONSEQUENT) return ta_error(reader, "conditional needs an alternate");
    if (marker.kind == TA_MATH_CALL && !expression->wants_operand) {
        if (!ta_math_argument(reader, body, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if ((marker.kind == TA_CONVERSION_CALL || marker.kind == TA_REGEX_CALL) && !expression->wants_operand) {
        if (!ta_conversion_argument(reader, &body->writer, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if (marker.kind == TA_NUMBER_CALL && !expression->wants_operand &&
        !ta_number_argument(reader, body, expression)) return false;
    if ((marker.kind == TA_COLLECTION_CALL || marker.kind == TA_COLLECTION_CONSTRUCTOR) && !expression->wants_operand) {
        if (!ta_collection_argument(reader, body, expression)) return false;
        marker = expression->operators[expression->count - 1];
    }
    if (marker.kind == TA_OBJECT_CALL || marker.kind == TA_METHOD_CALL || marker.kind == TA_BUILTIN_CALL || marker.kind == TA_CONSTRUCT_CALL || marker.kind == TA_VISITOR_CALL || marker.kind == TA_CONCAT_CALL || marker.kind == TA_APPLY_CALL) {
        if (!expression->wants_operand && !ta_object_argument(reader, body, expression)) return false;
        unsigned argc = marker.commas + (expression->wants_operand ? 0u : 1u);
        unsigned actual = argc;
        if (marker.kind == TA_METHOD_CALL && marker.opcode > body->program->arity)
            actual -= 2; /* The library's invokeCallback supplies receiver and callee explicitly. */
        if ((marker.kind == TA_METHOD_CALL || marker.kind == TA_BUILTIN_CALL || marker.kind == TA_CONSTRUCT_CALL || marker.kind == TA_VISITOR_CALL || marker.kind == TA_CONCAT_CALL) &&
            actual > body->program->arity) return ta_error(reader, "argument count exceeds image frame width");
        bool unary_call = marker.bare_call && argc == 1;
        if (marker.bare_call && !unary_call) {
            /* The strict receiver precedes the already evaluated callee and arguments. */
            if (!ta_argument_locals(reader, body, argc + 1)) return false;
            for (unsigned i = argc + 1; i > 0; --i)
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[i - 1]);
            ta_box_value(body, TA_VOID);
            for (unsigned i = 0; i <= argc; ++i)
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[i]);
        }
        if (!unary_call && marker.kind != TA_BUILTIN_CALL)
            for (unsigned i = argc; i < marker.opcode; ++i) ta_box_value(body, TA_VOID);
        if (unary_call) {
            ta_call_intrinsic(body, TA_INTRINSIC_CALL_UNARY);
        } else if (marker.kind == TA_APPLY_CALL) {
            if (!ta_apply_callback(reader, body, marker.function != 0, argc)) return false;
        } else if (marker.kind == TA_BUILTIN_CALL) {
            marker.commas = (uint8_t)argc;
            if (!ta_call_checked_builtin(reader, body, marker)) return false;
        } else if (marker.kind == TA_CONCAT_CALL) {
            if (!ta_call_concat(reader, body, argc)) return false;
        } else if (marker.kind == TA_VISITOR_CALL) {
            if (!ta_call_visitor(reader, body, marker, argc)) return false;
        } else if (marker.kind == TA_METHOD_CALL || marker.kind == TA_CONSTRUCT_CALL) {
            ta_integer(&body->writer, actual);
            ta_call_definition(body, marker.kind == TA_CONSTRUCT_CALL ? UINT32_MAX : TA_MAX_FUNCTIONS);
            if (marker.kind == TA_CONSTRUCT_CALL && marker.has_object) {
                ta_call_intrinsic(body, TA_INTRINSIC_BIND_SUPER);
                const ta_lexical *scope = ta_nonarrow_scope(body);
                if (scope && !ta_initialize_fields(reader, body, scope->fields, true)) return false;
            }
        } else {
            if (marker.function == TA_INTRINSIC_OBJECT_CREATE && argc >= 2) body->program->needs_descriptors = true;
            ta_call_intrinsic(body, (uint8_t)marker.function);
        }
        expression->types[expression->depth++] = marker.value_type;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_REDUCER_CALL) {
        if (expression->depth != marker.base + 3) return ta_error(reader, "invalid private reducer call");
        const ta_function *fn = &body->program->functions[marker.function];
        ta_arguments args = {.count = 3};
        ta_buffer *code = body->writer.output;
        if (ta_local_arguments((ta_bytes){code->data + marker.code_start, code->length - marker.code_start}, &args)) {
            code->length = marker.code_start;
            for (uint32_t i = 0; i < fn->parameter_count; ++i) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, args.slots[i]);
        } else {
            for (uint32_t i = 3; i > fn->parameter_count; --i) ta_write_byte(&body->writer, TA_OP_DROP);
        }
        ta_call_scalar(body, marker.function, marker.code_start);
        expression->depth = marker.base;
        expression->types[expression->depth++] = TA_NUMBER;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_PRIVATE_CALL) {
        if (!ta_private_call(body, expression, marker)) {
            body->retry_private = true;
            return false;
        }
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_RECEIVER_CALL) {
        if (!expression->wants_operand && !ta_ignored_argument(reader, body, expression)) return false;
        if (marker.function == TA_INTRINSIC_ITER_MAKE) ta_integer(&body->writer, marker.opcode);
        if (marker.function) ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[expression->depth++] = marker.value_type;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    if (marker.kind == TA_ARRAY_CALL) {
        if (!ta_finish_array_call(reader, body, expression)) return false;
        --expression->count;
        expression->wants_operand = false;
        ++reader->position;
        return true;
    }
    --expression->count;
    if (marker.kind == TA_GROUP) {
        if (expression->wants_operand || expression->depth != marker.base + 1)
            return ta_error(reader, "parentheses must hold one expression");
    } else if (marker.kind == TA_COLLECTION_CONSTRUCTOR) {
        if (marker.opcode == TA_ITER_OPTIONAL) {
            if (!ta_collect_iterable(reader, body, marker.value_type)) return false;
        } else ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[expression->depth++] = marker.value_type;
    } else if (marker.kind == TA_COLLECTION_CALL) {
        int needed = ta_collection_arity(marker.function);
        if (needed >= 0) {
            unsigned supplied = marker.commas + (expression->wants_operand ? 0u : 1u);
            while (supplied++ < (unsigned)needed) ta_box_value(body, TA_VOID);
        } else if (expression->wants_operand && marker.commas == 0 && marker.function != TA_INTRINSIC_SET_CLEAR) {
            ta_number_constant(&body->writer, 0);
            ta_integer(&body->writer, TA_VOID);
        }
        ta_call_intrinsic(body, (uint8_t)marker.function);
        expression->types[marker.base - 1] = marker.value_type;
    } else if (marker.kind == TA_REGEX_CALL) {
        if (marker.value_type != TA_STRING) {
            ta_box_value(body, marker.value_type ? marker.value_type : TA_VOID);
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_COERCE);
        }
        if (!ta_emit_matcher(reader, body, marker.matcher, false)) return false;
        expression->types[expression->depth++] = TA_BOOLEAN;
    } else if (marker.kind == TA_CONVERSION_CALL) {
        if (!ta_convert_value(reader, body, &marker)) return false;
        expression->types[expression->depth++] = (uint8_t)marker.function;
    } else if (marker.kind == TA_NUMBER_CALL) {
        if (expression->wants_operand && marker.commas == 0) ta_integer(&body->writer, 0);
        expression->types[expression->depth++] = TA_BOOLEAN;
    } else if (marker.kind == TA_MATH_CALL) {
        unsigned argc = marker.commas + (expression->wants_operand ? 0u : 1u);
        if (!ta_finish_math(reader, body, &marker, argc)) return false;
        expression->types[expression->depth++] = TA_NUMBER;
    } else {
        const ta_function *function = &body->program->functions[marker.function];
        uint32_t count = expression->depth - marker.base;
        if (count != marker.commas + (expression->wants_operand ? 0u : 1u))
            return ta_error(reader, "invalid function arguments");
        bool specialized = count == function->parameter_count;
        for (uint32_t i = 0; specialized && i < count; ++i)
            specialized = function->parameter_types[i] == expression->types[marker.base + i];
        if (specialized && marker.targets.first) specialized = ta_selected_call(body, &marker);
        if (!specialized) {
            if (!ta_general_arguments(reader, body, expression)) return false;
            expression->wants_operand = false;
            ++reader->position;
            return true;
        }
        expression->depth = marker.base;
        expression->types[expression->depth++] = function->result_type;
        if (function->infer_result && function->code.data == NULL) {
            uint8_t *assumed = &body->program->assumed_results[marker.function];
            if (*assumed != 0 && *assumed != function->result_type)
                return ta_error(reader, "recursive returns require a consistent representation");
            *assumed = function->result_type;
        }
        if (!marker.targets.first) ta_call_scalar(body, marker.function, marker.code_start);
    }
    expression->wants_operand = false;
    ++reader->position;
    return true;
}

/* Preserve the evaluated receiver as 'this' across method lookup and the
 * argument expressions. Nested calls may reuse the scratch slot safely. */
static bool ta_duplicate_receiver(ta_reader *reader, ta_body *body)
{
    uint32_t slot = ta_scratch_slot(body, TA_DYNAMIC);
    if (slot == UINT32_MAX) return ta_error(reader, "method call exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, slot);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, slot);
    return true;
}

static bool ta_assignment_opcode(ta_token token, uint8_t *opcode);

/* Keep the evaluated reference below its old value while evaluating the
 * right-hand side. Shared scratch slots hold no state across that evaluation,
 * so nested member assignments and calls can reuse them. */
static bool ta_read_for_write(ta_reader *reader, ta_body *body)
{
    if (!ta_argument_locals(reader, body, 2)) return false;
    uint32_t receiver = body->argument_slots[0], key = body->argument_slots[1];
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, key);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, key);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, key);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
    ta_box_value(body, TA_VOID);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, key);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
    return true;
}

/* The receiver stays below this element on the WASM stack. Each comma
 * commits one element, including an elision. A closing bracket commits
 * only a present element, so a trailing comma adds no hole. */
static bool ta_array_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator marker = expr->operators[expr->count - 1];
    bool close = ta_is(ta_peek(reader), "]");
    if (marker.kind == TA_ARRAY_INDEX) {
        if (!close || expr->wants_operand || expr->depth != marker.base + 1)
            return ta_error(reader, "expected property key");
        uint8_t key = expr->types[expr->depth - 1];
        ta_token follow = reader->position + 1 < reader->source->count ? reader->source->tokens[reader->position + 1] : (ta_token){0};
        bool construct = expr->count > 1 && expr->operators[expr->count - 2].kind == TA_NEW_TARGET;
        bool call = !construct && ta_is(follow, "(");
        uint8_t opcode = 0;
        bool assignment = ta_assignment_opcode(follow, &opcode);
        ta_operator *deletion = ta_delete_subject(reader, expr, expr->count - 1, reader->position + 1);
        uint32_t delayed = ta_delayed_call(reader, expr, expr->count - 1, reader->position + 1);
        if (assignment && expr->count > 1 && expr->operators[expr->count - 2].kind == TA_OPTIONAL_CHAIN)
            return ta_error(reader, "optional chain is not an assignment target");
        bool indexed = !deletion && !delayed && !call && !opcode && marker.value_type == TA_ARRAY && key == TA_NUMBER;
        if (!indexed) {
            size_t previous = body->writer.output->length;
            if (!ta_box_prior_arm(body, marker.code_start, marker.value_type)) return ta_error(reader, "property access exceeds workspace");
            if (call) {
                size_t end = body->writer.output->length;
                size_t insert = marker.code_start + (end - previous);
                if (!ta_duplicate_receiver(reader, body) || !ta_insert_conversion(body, insert, end)) return false;
            }
            ta_box_value(body, key);
        }
        if (delayed) {
            uint32_t saved = ta_scratch_slot(body, TA_DYNAMIC);
            if (saved == UINT32_MAX || !ta_argument_locals(reader, body, 1)) return ta_error(reader, "method call exceeds local limit");
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, body->argument_slots[0]);
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
            expr->reference_call = delayed;
        }
        if (call) {
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
            expr->depth = marker.base;
            expr->operators[expr->count - 1] = (ta_operator){.kind = TA_METHOD_CALL, .base = marker.base,
                .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
            expr->wants_operand = true;
            reader->position += 2;
            return true;
        }
        if (assignment) {
            if (opcode && !ta_read_for_write(reader, body)) return false;
            expr->operators[expr->count - 1] = (ta_operator){.kind = TA_ARRAY_WRITE, .base = marker.base, .opcode = opcode,
                .function = indexed ? TA_INTRINSIC_ARRAY_WRITE : TA_INTRINSIC_PROPERTY_WRITE};
            expr->depth = marker.base;
            expr->wants_operand = true;
            reader->position += 2;
            return true;
        }
        if (deletion) {
            ta_integer(&body->writer, deletion->opcode);
            ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_DELETE);
            deletion->function = 1;
            expr->types[expr->depth - 1] = TA_BOOLEAN;
        } else {
            ta_call_intrinsic(body, indexed ? TA_INTRINSIC_ARRAY_READ : TA_INTRINSIC_PROPERTY_READ);
            expr->types[expr->depth - 1] = TA_DYNAMIC;
        }
    } else {
        if (!expr->wants_operand) {
            if (expr->depth != marker.base + 1) return ta_error(reader, "invalid array element");
            ta_box_value(body, expr->types[--expr->depth]);
            ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_APPEND);
        } else if (!close) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_HOLE);
        if (close) expr->types[expr->depth++] = TA_ARRAY;
    }
    if (close) --expr->count;
    expr->wants_operand = !close;
    ++reader->position;
    return true;
}

static bool ta_needs_key_name(const ta_reader *reader, const ta_body *body)
{
    uint32_t i = reader->position;
    while (i < reader->source->count) {
        ta_token token = reader->source->tokens[i++];
        if (token.closure)
            return token.inferred_name == UINT32_MAX && !body->program->closures[token.closure - 1]->source.name.length;
        if (!ta_is(token, "(")) break;
    }
    return false;
}

/* get and set are also ordinary method and shorthand property names.
 * The parser accepts an accessor prefix only before a second property name. */
static uint8_t ta_accessor_prefix(ta_reader *r)
{
    ta_token prefix = ta_peek(r);
    if ((!ta_is(prefix, "get") && !ta_is(prefix, "set")) || r->position + 1 >= r->source->count) return 0;
    ta_token key = r->source->tokens[r->position + 1];
    if (key.kind != TA_WORD && key.kind != TA_LITERAL_NUMBER && key.kind != TA_LITERAL_STRING && !ta_is(key, "[")) return 0;
    ++r->position;
    return ta_is(prefix, "get") ? TA_METHOD_GET : TA_METHOD_SET;
}

static bool ta_check_accessor(ta_reader *r, const ta_body *body, uint8_t accessor)
{
    if (!accessor) return true;
    ta_token fn = ta_peek(r);
    if (fn.form != TA_FORM_METHOD || !fn.closure) return ta_error(r, "expected accessor declaration");
    uint32_t parameters = body->program->closures[fn.closure - 1]->source.parameter_count;
    if (accessor == TA_METHOD_GET && parameters != 0) return ta_error(r, "getter must have no parameters");
    if (accessor == TA_METHOD_SET && parameters != 1) return ta_error(r, "setter must have one parameter");
    return true;
}

/* A fixed own-key sequence is immutable image data. Member spans come from
 * tinyparse, so calls, nested literals and suspended RHSs stay on the
 * ordinary expression path. Return zero to use incremental definitions. */
static unsigned ta_literal_layout(ta_reader *reader, ta_body *body, uint32_t *descriptor)
{
    const ta_tokens *source = reader->source;
    uint32_t at = reader->position;
    const ta_token *fields[TA_LITERAL_FIELDS];
    unsigned count = 0;
    while (at < source->count && !ta_is(source->tokens[at], "}")) {
        const ta_token *field = &source->tokens[at];
        if (count == TA_LITERAL_FIELDS || field->type_fact != TA_LITERAL_MEMBER ||
            (field->kind != TA_WORD && field->kind != TA_LITERAL_STRING)) return 0;
        const ta_token *after = field + 1;
        if (!ta_is(*after, ":") && !ta_is(*after, ",") && !ta_is(*after, "}")) return 0;
        if (ta_is(*after, ":")) {
            ta_reader value = *reader;
            value.position = at + 2;
            if (ta_needs_key_name(&value, body)) return 0;
        }
        fields[count++] = field;
        at = ta_token_at_byte(reader, field->type_end);
        if (at < source->count && ta_is(source->tokens[at], ",")) ++at;
    }
    if (!count) return 0;
    ta_bytes names[TA_LITERAL_FIELDS];
    uint32_t refs[TA_LITERAL_FIELDS], hash = 2166136261u;
    for (unsigned i = 0; i < count; ++i) {
        if (!ta_intern_string(reader, body, *fields[i], &refs[i], &names[i]) || !ta_image_field_name(names[i])) return 0;
        for (unsigned j = 0; j < i; ++j) if (ta_equal(names[i], names[j])) return 0;
        hash = (hash ^ (uint32_t)names[i].length) * 16777619u;
        for (size_t j = 0; j < names[i].length; ++j) hash = (hash ^ names[i].data[j]) * 16777619u;
    }
    ta_program *program = body->program;
    const ta_image_layout **bucket = &program->layout_buckets[hash % 64];
    ta_bytes data = {program->data.data, program->data.length};
    for (const ta_image_layout *layout = *bucket; layout; layout = layout->bucket_next) {
        if (layout->hash != hash || layout->count != count) continue;
        unsigned i = 0;
        for (; i < count; ++i) {
            ta_bytes previous;
            if (layout->names[i] != refs[i] &&
                (!ta_literal_utf16_at(data, layout->names[i], &previous) || !ta_equal(previous, names[i]))) break;
        }
        if (i == count) { *descriptor = layout->index; return count; }
    }
    size_t names_bytes = count * sizeof *refs;
    ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + names_bytes, _Alignof(ta_image_layout));
    if (!layout) { ta_error(reader, "literal layout exceeds image workspace"); return 0; }
    layout->previous = program->layouts;
    layout->index = layout->previous ? layout->previous->index + 1 : 0;
    layout->hash = hash;
    layout->bucket_next = *bucket;
    layout->count = count;
    ta_copy(layout->names, refs, names_bytes);
    *bucket = layout;
    program->layouts = layout;
    *descriptor = layout->index;
    return count;
}

enum { TA_LITERAL_NAME, TA_COMPUTED_NAME, TA_LITERAL_VALUE, TA_LITERAL_NAMED_VALUE, TA_LITERAL_PROTO, TA_LITERAL_SPREAD };

/* The object and key stay on the WASM stack while the value is evaluated.
 * Reusing an expression marker for each member bounds workspace by nesting. */
static bool ta_class_method(ta_reader *r, ta_body *body, ta_operator *marker)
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

static bool ta_class_element(ta_reader *r, ta_body *body, ta_expression *expr)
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
        if (ta_peek(r).text.length && ta_peek(r).text.data[0] == '#') return ta_error(r, "private class field requires a private brand");
    } else if (marker->has_object) ++r->position;
    if (marker->field && ta_class_named_key(ta_peek(r), marker->has_object ? "prototype" : "constructor"))
        return ta_error(r, "reserved class field name");
    marker->accessor = ta_accessor_prefix(r);
    if (marker->accessor && ta_class_named_key(ta_peek(r), marker->has_object ? "prototype" : "constructor"))
        return ta_error(r, "reserved class accessor name");
    if (ta_take(r, "[")) { marker->opcode = TA_COMPUTED_NAME; return true; }
    ta_token key = ta_peek(r);
    if (key.kind == TA_WORD || key.kind == TA_LITERAL_STRING) {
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

static bool ta_literal_name(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *marker = &expr->operators[expr->count - 1];
    if (ta_take(reader, "}")) {
        if (marker->function) ta_call_intrinsic(body, TA_ALL_INTRINSICS + marker->function - 1);
        else if (!marker->has_object) ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
        expr->types[expr->depth++] = TA_RECORD;
        --expr->count;
        expr->wants_operand = false;
        return true;
    }
    marker->accessor = ta_accessor_prefix(reader);
    ta_token name = ta_peek(reader);
    if (marker->function) {
        ++reader->position;
        if (!ta_take(reader, ":")) --reader->position; /* Shorthand binding. */
        marker->opcode = TA_LITERAL_VALUE;
        return true;
    }
    if (!marker->has_object && (marker->accessor || (name.kind != TA_WORD && name.kind != TA_LITERAL_STRING))) {
        ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
        marker->has_object = true;
    }
    if (ta_take(reader, "...")) { marker->opcode = TA_LITERAL_SPREAD; return true; }
    if (ta_take(reader, "[")) { marker->opcode = TA_COMPUTED_NAME; return true; }
    bool proto = false;
    if (name.kind == TA_WORD || name.kind == TA_LITERAL_STRING) {
        ta_bytes decoded;
        uint32_t offset;
        if (!ta_intern_string(reader, body, name, &offset, &decoded)) return false;
        static const uint8_t proto_units[] = "_\0_\0p\0r\0o\0t\0o\0_\0_";
        proto = ta_equal(decoded, (ta_bytes){proto_units, sizeof proto_units});
        if (proto && !marker->has_object) {
            ta_call_intrinsic(body, TA_INTRINSIC_OBJECT_LITERAL);
            marker->has_object = true;
        }
        ta_integer(&body->writer, offset);
        if (marker->has_object) ta_box_value(body, TA_STRING);
    } else if (ta_bigint_token(name)) {
        if (!ta_emit_bigint(reader, body, name.text)) return false;
        ta_box_value(body, TA_BIGINT);
    } else if (name.kind == TA_LITERAL_NUMBER) {
        double n;
        if (!ta_parse_number(name.text, TA_NUMBER_SOURCE, &n)) return ta_error(reader, "invalid numeric property name");
        ta_number_constant(&body->writer, n);
        ta_box_value(body, TA_NUMBER);
    } else return ta_error(reader, "expected object property name");
    ++reader->position;
    if (!ta_check_accessor(reader, body, marker->accessor)) return false;
    if (ta_peek(reader).form == TA_FORM_METHOD) proto = false;
    else if (!ta_take(reader, ":")) {
        if (name.kind != TA_WORD || (!ta_is(ta_peek(reader), ",") && !ta_is(ta_peek(reader), "}")))
            return ta_error(reader, "expected colon or shorthand object property");
        --reader->position; /* Evaluate the shorthand binding as the member value. */
        proto = false;
    }
    if (proto && marker->saved_slot) return ta_error(reader, "duplicate object literal prototype");
    if (proto) marker->saved_slot = 1;
    marker->opcode = proto ? TA_LITERAL_PROTO : ta_needs_key_name(reader, body) ? TA_LITERAL_NAMED_VALUE : TA_LITERAL_VALUE;
    return true;
}

static bool ta_literal_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator *marker = &expr->operators[expr->count - 1];
    if (expr->wants_operand || expr->depth != marker->base + 1) return ta_error(reader, "missing object key or value");
    uint8_t type = expr->types[--expr->depth];
    bool accessor_value = marker->accessor && marker->opcode != TA_COMPUTED_NAME;
    if (!accessor_value) ta_box_value(body, type);
    if (marker->opcode == TA_COMPUTED_NAME) {
        if (!ta_expect(reader, "]") || (ta_peek(reader).form != TA_FORM_METHOD && !ta_expect(reader, ":"))) return false;
        if (!ta_check_accessor(reader, body, marker->accessor)) return false;
        if (ta_object_type(type) || type == TA_DYNAMIC) ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
        marker->opcode = ta_needs_key_name(reader, body) ? TA_LITERAL_NAMED_VALUE : TA_LITERAL_VALUE;
    } else {
        uint8_t init = !marker->has_object ? TA_INTRINSIC_OBJECT_FROM_FIELD :
            marker->opcode == TA_LITERAL_PROTO ? TA_INTRINSIC_OBJECT_LITERAL_PROTO : TA_INTRINSIC_OBJECT_DEFINE;
        if (marker->opcode == TA_LITERAL_NAMED_VALUE) init = TA_INTRINSIC_OBJECT_DEFINE_NAMED;
        if (marker->opcode == TA_LITERAL_SPREAD) init = TA_INTRINSIC_OBJECT_SPREAD;
        if (accessor_value) {
            ta_integer(&body->writer, TA_METHOD_LITERAL | marker->accessor);
            init = TA_INTRINSIC_CLASS_METHOD;
        }
        if (!marker->function) ta_call_intrinsic(body, init);
        marker->has_object = true;
        if (ta_take(reader, "}")) {
            if (marker->function) ta_call_intrinsic(body, TA_ALL_INTRINSICS + marker->function - 1);
            expr->types[expr->depth++] = TA_RECORD;
            --expr->count;
            expr->wants_operand = false;
            return true;
        }
        if (!ta_expect(reader, ",")) return false;
        marker->opcode = TA_LITERAL_NAME;
    }
    expr->wants_operand = true;
    return true;
}

static bool ta_has_group(const ta_expression *expression)
{
    for (uint32_t index = 0; index < expression->count; ++index)
        if (expression->operators[index].kind <= TA_ARRAY_INDEX) return true;
    return false;
}

static bool ta_conditional(ta_reader *reader, ta_body *body, ta_expression *expression)
{
    if (ta_take(reader, "?")) {
        /* Binary operators bind tighter. An enclosing yield or alternate
         * waits until this whole conditional has produced its value. */
        while (expression->count != 0 && expression->operators[expression->count - 1].precedence != 0 &&
               expression->operators[expression->count - 1].kind >= TA_UNARY)
            if (!ta_reduce(reader, body, expression)) return false;
        if (expression->depth == 0 || !ta_truth(reader, body, expression->types[--expression->depth])) return false;
        ta_write_byte(&body->writer, TA_OP_IF);
        ta_operator marker = {.kind = TA_CONSEQUENT, .base = expression->depth,
                              .code_start = body->writer.output->length};
        ta_write_byte(&body->writer, TA_VOID);
        ++body->labels;
        expression->operators[expression->count++] = marker;
    } else {
        ++reader->position; /* colon */
        if (!ta_flush(reader, body, expression)) return false;
        if (expression->count == 0) return ta_error(reader, "unexpected conditional separator");
        ta_operator *marker = &expression->operators[expression->count - 1];
        if (marker->kind != TA_CONSEQUENT || expression->depth != marker->base + 1)
            return ta_error(reader, "conditional needs a consequent");
        marker->kind = TA_ALTERNATE;
        marker->value_type = expression->types[--expression->depth];
        if (body->writer.failed) return false;
        body->writer.output->data[marker->code_start] = ta_wasm_type(marker->value_type);
        marker->branch_end = body->writer.output->length;
        ta_write_byte(&body->writer, TA_OP_ELSE);
    }
    expression->wants_operand = true;
    return true;
}

/* A prefix stays on the WASM stack while the next substitution evaluates.
 * Converting each result here preserves left-to-right ToString effects.
 * Adjacent lexical text chunks share one cooked image literal. */
static bool ta_template_part(ta_reader *reader, ta_body *body, ta_expression *expr, bool prefix)
{
    ta_token first = ta_peek(reader);
    while (ta_peek(reader).kind == TA_TEMPLATE_CHUNK) ++reader->position;
    ta_token delimiter = ta_peek(reader);
    if (delimiter.kind != TA_SUBSTITUTION_BEGIN && delimiter.kind != TA_TEMPLATE_END)
        return ta_error(reader, "expected a template delimiter");
    if (delimiter.offset > first.offset || (!prefix && delimiter.kind == TA_TEMPLATE_END)) {
        first.kind = TA_TEMPLATE_CHUNK;
        first.text.length = delimiter.offset - first.offset;
        if (!ta_emit_string(reader, body, first)) return false;
        if (prefix) ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
        prefix = true;
    }
    ++reader->position;
    if (delimiter.kind == TA_TEMPLATE_END) {
        expr->types[expr->depth++] = TA_STRING;
        expr->wants_operand = false;
    } else {
        expr->operators[expr->count++] = (ta_operator){.kind = TA_TEMPLATE_GROUP,
            .base = expr->depth, .value_type = prefix ? TA_STRING : 0};
        expr->wants_operand = true;
    }
    return true;
}

/* Member access belongs to the constructor target. The following
 * argument list, if present, belongs to new rather than to that member. */
static bool ta_begin_construct(ta_reader *reader, ta_body *body, ta_expression *expr, bool arguments)
{
    ta_operator *pending = &expr->operators[expr->count - 1];
    if (expr->depth != pending->base + 1) return ta_error(reader, "expected constructor expression");
    ta_box_value(body, expr->types[--expr->depth]);
    /* new C(args) evaluates C once and supplies it as both target and newTarget. */
    uint32_t target = ta_scratch_slot(body, TA_DYNAMIC);
    if (target == UINT32_MAX) return ta_error(reader, "constructor target exceeds local limit");
    ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, target);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, target);
    if (arguments) {
        ++reader->position;
        *pending = (ta_operator){.kind = TA_CONSTRUCT_CALL, .base = expr->depth,
            .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
        expr->wants_operand = true;
    } else {
        for (unsigned i = 0; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
        ta_integer(&body->writer, 0);
        ta_call_definition(body, UINT32_MAX);
        --expr->count;
        expr->types[expr->depth++] = TA_DYNAMIC;
    }
    return true;
}

static bool ta_begin_optional(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    if (!expr->depth || expr->wants_operand) return ta_error(reader, "optional chain requires a receiver");
    if (expr->count + 1 >= TA_MAX_LOCALS) return ta_error(reader, "optional chain exceeds expression workspace");
    uint32_t base = expr->depth - 1, saved;
    ta_box_value(body, expr->types[base]);
    if (!ta_nullish_condition(reader, body, &saved)) return false;
    ta_write_byte(&body->writer, TA_OP_I32_EQZ);
    ta_write_byte(&body->writer, TA_OP_IF);
    ta_operator guard = {.kind = TA_OPTIONAL_CHAIN, .base = base, .code_start = body->writer.output->length};
    ta_write_byte(&body->writer, TA_I64);
    ++body->labels;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
    expr->types[base] = TA_DYNAMIC;
    expr->operators[expr->count++] = guard;
    return true;
}

static bool ta_finish_optional(ta_reader *reader, ta_body *body, ta_expression *expr)
{
    ta_operator guard = expr->operators[--expr->count];
    if (expr->depth != guard.base + 1 || expr->wants_operand || body->writer.failed)
        return ta_error(reader, "incomplete optional chain or exhausted code workspace");
    ta_operator *subject = ta_delete_subject(reader, expr, expr->count, reader->position);
    bool removed = subject && subject->function;
    if (removed) body->writer.output->data[guard.code_start] = TA_BOOLEAN;
    else ta_box_value(body, expr->types[guard.base]);
    ta_write_byte(&body->writer, TA_OP_ELSE);
    if (body->argument_slot_count) {
        ta_box_value(body, TA_VOID);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[0]);
    }
    if (removed) ta_integer(&body->writer, 1);
    else ta_box_value(body, TA_VOID);
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
    expr->types[guard.base] = removed ? TA_BOOLEAN : TA_DYNAMIC;
    return true;
}

static uint8_t ta_compile_expression(ta_reader *reader, ta_body *body)
{
    ta_expression expression = {.wants_operand = true};
    while (reader->position < reader->source->count) {
        if (expression.count >= TA_MAX_LOCALS || expression.depth >= TA_MAX_LOCALS) {
            ta_error(reader, "expression exceeds the workspace limit");
            return 0;
        }
        ta_token token = ta_peek(reader);
        bool new_target = !expression.wants_operand && ta_pending_construct(&expression);
        bool optional_name = false;
        if (ta_is(token, "?.")) {
            if (new_target) { ta_error(reader, "cannot use an optional chain as a constructor"); return 0; }
            if (!ta_begin_optional(reader, body, &expression)) return 0;
            ++reader->position;
            token = ta_peek(reader);
            if (!ta_is(token, "[") && !ta_is(token, "(")) {
                if (token.kind != TA_WORD) { ta_error(reader, "expected optional property or call"); return 0; }
                optional_name = true;
            }
        } else if (expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN &&
                   !ta_is(token, ".") && !ta_is(token, "[") && !ta_is(token, "(")) {
            if (!ta_finish_optional(reader, body, &expression)) return 0;
            continue;
        }
        if (new_target && !ta_is(token, ".") && !ta_is(token, "[")) {
            if (!ta_begin_construct(reader, body, &expression, ta_is(token, "("))) return 0;
            continue;
        }
        if (token.kind == TA_ASSERTION) {
            /* "a + b as T * c" groups as "(a + b) * c". The type carries
             * no runtime guarantee, but its operator closes pending
             * operations at relational precedence and above. */
            if (expression.wants_operand) { ta_error(reader, "missing asserted value"); return 0; }
            while (expression.count && expression.operators[expression.count - 1].kind >= TA_UNARY &&
                   expression.operators[expression.count - 1].precedence >= 7)
                if (!ta_reduce(reader, body, &expression)) return 0;
            ++reader->position;
            continue;
        }
        if (ta_is(token, "{") && !expression.wants_operand) {
            uint32_t group = expression.count;
            while (group && expression.operators[group - 1].precedence) --group;
            if (group && expression.operators[group - 1].kind == TA_CLASS_HERITAGE &&
                expression.operators[group - 1].code_start == token.offset) {
                if (!ta_flush(reader, body, &expression)) return 0;
                ta_operator *marker = &expression.operators[group - 1];
                if (expression.depth != marker->base + 1) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_reader ctor = *reader;
                if (!ta_emit_closure(&ctor, body, marker->commas)) return 0;
                ta_call_intrinsic(body, TA_INTRINSIC_CLASS_EXTENDS);
                if (!ta_class_runtime_name(reader, body, (uint32_t)marker->branch_end)) return 0;
                marker->kind = TA_CLASS_LITERAL;
                expression.wants_operand = true;
                ++reader->position;
                continue;
            }
        }
        bool has_group = ta_has_group(&expression);
        if (token.kind == TA_TEMPLATE_BEGIN) {
            if (!expression.wants_operand) {
                ta_error(reader, "tagged template calls are not implemented");
                return 0;
            }
            ++reader->position;
            if (!ta_template_part(reader, body, &expression, false)) return 0;
            continue;
        }
        if (token.kind == TA_SUBSTITUTION_END) {
            if (!ta_flush(reader, body, &expression) || !expression.count) return 0;
            ta_operator marker = expression.operators[--expression.count];
            if (marker.kind != TA_TEMPLATE_GROUP || expression.depth != marker.base + 1) {
                ta_error(reader, "expected one template substitution");
                return 0;
            }
            uint8_t type = expression.types[--expression.depth];
            if (type != TA_STRING) {
                ta_box_value(body, type);
                ta_call_intrinsic(body, TA_INTRINSIC_STRING_COERCE);
            }
            if (marker.value_type == TA_STRING) ta_call_intrinsic(body, TA_INTRINSIC_STRING_CONCAT);
            ++reader->position;
            if (!ta_template_part(reader, body, &expression, true)) return 0;
            continue;
        }
        if (expression.count && expression.operators[expression.count - 1].kind == TA_CLASS_LITERAL &&
            expression.operators[expression.count - 1].opcode == TA_LITERAL_NAME) {
            if (!ta_class_element(reader, body, &expression)) return 0;
            continue;
        }
        if (expression.count && expression.operators[expression.count - 1].kind == TA_OBJECT_LITERAL &&
            expression.operators[expression.count - 1].opcode == TA_LITERAL_NAME) {
            if (!ta_literal_name(reader, body, &expression)) return 0;
            continue;
        }
        if (expression.wants_operand && ta_take(reader, "{")) {
            /* Collect known own-key names while operands still follow normal
             * expression evaluation, including calls and suspension. */
            uint32_t descriptor = 0;
            unsigned fields = ta_literal_layout(reader, body, &descriptor);
            if (reader->compilation->status != TA_TINYSCRIPT_OK) return 0;
            if (fields) ta_integer(&body->writer, descriptor);
            expression.operators[expression.count++] = (ta_operator){.kind = TA_OBJECT_LITERAL, .base = expression.depth, .function = fields};
            continue;
        }
        if (ta_take(reader, "[")) {
            ta_operator marker = {.kind = TA_ARRAY_LITERAL};
            if (expression.wants_operand) ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_NEW);
            else {
                if (expression.depth == 0) return 0;
                marker.kind = TA_ARRAY_INDEX;
                marker.value_type = expression.types[--expression.depth];
                marker.code_start = body->writer.output->length;
            }
            marker.base = expression.depth;
            expression.operators[expression.count++] = marker;
            expression.wants_operand = true;
            continue;
        }
        if ((ta_is(token, "]") || ta_is(token, ",") || ta_is(token, "}")) && has_group) {
            if (!ta_flush(reader, body, &expression) || expression.count == 0) return 0;
            uint8_t kind = expression.operators[expression.count - 1].kind;
            if (kind == TA_SUPER_KEY) {
                ta_operator marker = expression.operators[--expression.count];
                if (!ta_expect(reader, "]") || expression.depth != marker.base + 1) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
                if (!ta_super_get(reader, body, &expression)) return 0;
                continue;
            }
            if (kind == TA_CLASS_LITERAL) {
                ta_operator *marker = &expression.operators[expression.count - 1];
                if (expression.depth != marker->base + 1 || !ta_expect(reader, "]")) return 0;
                ta_box_value(body, expression.types[--expression.depth]);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_NAME);
                if (!ta_class_method(reader, body, marker)) return 0;
                expression.wants_operand = true;
                continue;
            }
            if (kind == TA_OBJECT_LITERAL) {
                if (!ta_literal_delimiter(reader, body, &expression)) return 0;
                continue;
            }
            if (kind == TA_ARRAY_LITERAL || kind == TA_ARRAY_INDEX) {
                if (!ta_array_delimiter(reader, body, &expression)) return 0;
                continue;
            }
            if (ta_is(token, "]")) { ta_error(reader, "unexpected closing bracket"); return 0; }
        }
        if (ta_is(token, ")") && has_group) {
            if (!ta_close_expression(reader, body, &expression)) return 0;
        } else if (expression.wants_operand) {
            if (!ta_operand(reader, body, &expression)) return 0;
        } else if (ta_take(reader, "(")) {
            uint8_t callee = expression.types[--expression.depth];
            ta_box_value(body, callee);
            bool method = expression.reference_call == reader->position;
            if (method) {
                uint32_t saved = ta_scratch_slot(body, TA_DYNAMIC);
                if (saved == UINT32_MAX) { ta_error(reader, "method call exceeds local limit"); return 0; }
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, body->argument_slots[0]);
                ta_box_value(body, TA_VOID);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, body->argument_slots[0]);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
                expression.reference_call = 0;
            }
            expression.operators[expression.count++] = (ta_operator){.kind = TA_METHOD_CALL, .base = expression.depth,
                .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC, .bare_call = !method};
            expression.wants_operand = true;
        } else if (optional_name || ta_take(reader, ".")) {
            uint8_t receiver = expression.depth ? expression.types[expression.depth - 1] : 0;
            ta_operator *deletion = ta_delete_subject(reader, &expression, expression.count, reader->position + 1);
            if (deletion) {
                ta_box_value(body, receiver);
                if (!ta_emit_string(reader, body, ta_peek(reader))) return 0;
                ta_box_value(body, TA_STRING);
                ta_integer(&body->writer, deletion->opcode);
                ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_DELETE);
                deletion->function = 1;
                ++reader->position;
                expression.types[expression.depth - 1] = TA_BOOLEAN;
                continue;
            }
            uint32_t delayed = ta_delayed_call(reader, &expression, expression.count, reader->position + 1);
            if (delayed) {
                if (!ta_argument_locals(reader, body, 1)) return 0;
                ta_box_value(body, receiver);
                ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, body->argument_slots[0]);
                if (!ta_emit_string(reader, body, ta_peek(reader))) return 0;
                ta_call_intrinsic(body, TA_INTRINSIC_VALUE_READ_FIELD);
                ++reader->position;
                expression.types[expression.depth - 1] = TA_DYNAMIC;
                expression.reference_call = delayed;
                continue;
            }
            if (!new_target && (receiver == TA_ARRAY || receiver == TA_DYNAMIC) && reader->position + 1 < reader->source->count &&
                ta_is(reader->source->tokens[reader->position + 1], "(")) {
                ta_token field = ta_peek(reader);
                uint32_t method = 0;
                while (method < TA_ARRAY_VISITORS && !ta_is(field, ta_array_visitors[method].name)) ++method;
                bool concat = ta_is(field, "concat");
                if (method < TA_ARRAY_VISITORS || concat) {
                    reader->position += 2;
                    ta_box_value(body, receiver);
                    if (!ta_duplicate_receiver(reader, body) || !ta_emit_string(reader, body, field)) return 0;
                    ta_box_value(body, TA_STRING);
                    ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_LOOKUP_METHOD);
                    uint32_t kept = body->program->arity < 2 ? 2 : body->program->arity;
                    expression.operators[expression.count++] = (ta_operator){.kind = concat ? TA_CONCAT_CALL : TA_VISITOR_CALL,
                        .base = --expression.depth, .saved_slot = reader->position, .opcode = concat ? 0 : (uint8_t)kept, .function = method, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                    continue;
                }
            }
            bool builtin_object = ta_collection_type(receiver) || ta_weak_collection_type(receiver) || receiver == TA_WEAK_REF;
            ta_token follow = reader->position + 1 < reader->source->count ? reader->source->tokens[reader->position + 1] : (ta_token){0};
            bool next_call = !new_target && ta_is(follow, "(");
            uint8_t opcode = 0;
            bool assignment = ta_assignment_opcode(follow, &opcode);
            if (assignment && expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN) {
                ta_error(reader, "optional chain is not an assignment target");
                return 0;
            }
            if (receiver == TA_STRING && next_call) {
                unsigned method = 0;
                for (unsigned i = 0; i < sizeof ta_builtin_members / sizeof ta_builtin_members[0]; ++i) {
                    if (ta_builtin_members[i].owner == TA_STRING && ta_is(ta_peek(reader), ta_builtin_members[i].name)) {
                        method = ta_builtin_members[i].intrinsic;
                        break;
                    }
                }
                if (method && ta_intrinsics[method].native) {
                    reader->position += 2;
                    ta_box_value(body, receiver);
                    if (!ta_duplicate_receiver(reader, body)) return 0;
                    ta_integer(&body->writer, method);
                    ta_call_intrinsic(body, TA_INTRINSIC_BUILTIN_OVERRIDE);
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_BUILTIN_CALL,
                        .function = method, .base = --expression.depth, .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                    continue;
                }
            }
            bool string_field = receiver == TA_STRING && (!ta_is(ta_peek(reader), "length") ||
                (reader->position + 1 < reader->source->count && ta_is(reader->source->tokens[reader->position + 1], "=")));
            bool builtin_field = builtin_object && !(ta_collection_type(receiver) && ta_is(ta_peek(reader), "size"));
            bool iterator_field = receiver == TA_ITERATOR || (ta_collection_type(receiver) &&
                (ta_is(ta_peek(reader), "keys") || ta_is(ta_peek(reader), "values") || ta_is(ta_peek(reader), "entries")));
            bool array_field = receiver == TA_ARRAY && !ta_is(ta_peek(reader), "length");
            if (opcode || receiver == TA_RECORD || receiver == TA_DYNAMIC || receiver == TA_FUNCTION || receiver == TA_SYMBOL || receiver == TA_BOOLEAN || receiver == TA_NUMBER || receiver == TA_BIGINT || receiver == TA_NULL || receiver == TA_VOID || array_field || string_field || iterator_field || (builtin_field && !next_call) ||
                ta_is(ta_peek(reader), "propertyIsEnumerable") || ta_is(ta_peek(reader), "hasOwnProperty") ||
                ta_is(ta_peek(reader), "isPrototypeOf") || (ta_object_type(receiver) && ta_is(ta_peek(reader), "valueOf")) ||
                ((builtin_object || receiver == TA_ITERATOR) && ta_is(ta_peek(reader), "toString"))) {
                ta_token field = ta_peek(reader);
                if (field.kind != TA_WORD) { ta_error(reader, "expected property name"); return 0; }
                ++reader->position;
                bool call = next_call;
                const ta_token *member = NULL;
                int32_t slot = -1;
                if (expression.shape_field == reader->position - 1) {
                    if (expression.shape)
                        slot = ta_shape_slot(&body->program->sources[reader->source_index], expression.shape, field, &member);
                    int32_t supplied = ta_host_slot(expression.host_layout, field.text);
                    if (supplied >= 0) slot = supplied;
                }
                expression.host_layout = NULL;
                if (!call && !assignment) {
                    if (slot >= 0 || (receiver != TA_RECORD && receiver != TA_DYNAMIC)) ta_box_value(body, receiver);
                    if (!ta_emit_string(reader, body, field)) return 0;
                    if (slot >= 0) {
                        ta_integer(&body->writer, (uint32_t)slot);
                        ta_call_intrinsic(body, TA_INTRINSIC_SHAPE_READ);
                    } else ta_call_intrinsic(body, receiver == TA_RECORD ? TA_INTRINSIC_OBJECT_READ_FIELD : TA_INTRINSIC_VALUE_READ_FIELD);
                    if (member && ta_is(ta_peek(reader), ".")) {
                        ta_reader declaration = *reader;
                        declaration.source = &body->program->sources[reader->source_index];
                        expression.shape = ta_nested_shape(&declaration, member);
                        expression.shape_field = reader->position + 1;
                    }
                    expression.types[expression.depth - 1] = TA_DYNAMIC;
                    continue;
                }
                ta_box_value(body, receiver);
                if (slot >= 0 && assignment) {
                    uint32_t name, saved = 0;
                    if (!ta_intern_string(reader, body, field, &name, NULL)) return 0;
                    if (opcode) {
                        if (!ta_argument_locals(reader, body, 1)) return 0;
                        saved = body->argument_slots[0];
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_TEE, saved);
                    }
                    ta_integer(&body->writer, name);
                    ta_integer(&body->writer, (uint32_t)slot);
                    if (opcode) {
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, saved);
                        ta_box_value(body, TA_VOID);
                        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, saved);
                        ta_integer(&body->writer, name);
                        ta_integer(&body->writer, (uint32_t)slot);
                        ta_call_intrinsic(body, TA_INTRINSIC_SHAPE_READ);
                    }
                    ++reader->position;
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_ARRAY_WRITE, .opcode = opcode,
                        .function = TA_INTRINSIC_SHAPE_WRITE, .base = --expression.depth};
                    expression.wants_operand = true;
                    continue;
                }
                if (call && !ta_duplicate_receiver(reader, body)) return 0;
                if (!ta_emit_string(reader, body, field)) return 0;
                ta_box_value(body, TA_STRING);
                if (call) {
                    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
                    ++reader->position;
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_METHOD_CALL,
                        .base = --expression.depth, .opcode = (uint8_t)body->program->arity, .value_type = TA_DYNAMIC};
                    expression.wants_operand = true;
                } else {
                    ++reader->position;
                    if (opcode && !ta_read_for_write(reader, body)) return 0;
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_ARRAY_WRITE, .opcode = opcode,
                        .function = TA_INTRINSIC_PROPERTY_WRITE, .base = --expression.depth};
                    expression.wants_operand = true;
                }
                continue;
            }
            if (receiver == TA_ARRAY) {
                if (!ta_expect(reader, "length")) return 0;
                if (ta_take(reader, "=")) {
                    expression.operators[expression.count++] = (ta_operator){.kind = TA_ARRAY_WRITE,
                        .function = TA_INTRINSIC_ARRAY_SET_LENGTH, .base = --expression.depth};
                    expression.wants_operand = true;
                    continue;
                }
                ta_call_intrinsic(body, TA_INTRINSIC_ARRAY_LENGTH);
                expression.types[expression.depth - 1] = TA_NUMBER;
                continue;
            }
            if (receiver == TA_WEAK_REF && ta_take(reader, "deref")) {
                if (!ta_expect(reader, "(")) return 0;
                expression.operators[expression.count++] = (ta_operator){.kind = TA_OBJECT_CALL, .base = --expression.depth,
                    .function = TA_INTRINSIC_WEAK_REF_DEREF, .value_type = TA_DYNAMIC};
                expression.wants_operand = true;
                continue;
            }
            if (ta_collection_type(receiver) || ta_weak_collection_type(receiver)) {
                if (!ta_builtin_member(reader, body, &expression)) return 0;
                continue;
            }
            if (receiver != TA_STRING || !ta_take(reader, "length")) {
                ta_error(reader, "unsupported member receiver");
                return 0;
            }
            ta_call_intrinsic(body, TA_INTRINSIC_STRING_LENGTH);
            ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
            expression.types[expression.depth - 1] = TA_NUMBER;
        } else if (ta_is(token, "?") || ta_is(token, ":")) {
            if (!ta_conditional(reader, body, &expression)) return 0;
        } else if (ta_is(token, ",") && has_group) {
            if (!ta_flush(reader, body, &expression)) return 0;
            ta_operator *marker = &expression.operators[expression.count - 1];
            if (marker->kind == TA_FUNCTION_CALL) ta_call_argument(body, &expression, marker);
            if (marker->kind == TA_OBJECT_CALL || marker->kind == TA_METHOD_CALL || marker->kind == TA_BUILTIN_CALL || marker->kind == TA_CONSTRUCT_CALL || marker->kind == TA_VISITOR_CALL || marker->kind == TA_CONCAT_CALL || marker->kind == TA_APPLY_CALL) {
                if (!ta_object_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_RECEIVER_CALL) {
                if (!ta_ignored_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_ARRAY_CALL) {
                if (!ta_array_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_COLLECTION_CALL || marker->kind == TA_COLLECTION_CONSTRUCTOR) {
                if (!ta_collection_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_CONVERSION_CALL || marker->kind == TA_REGEX_CALL) {
                if (!ta_conversion_argument(reader, &body->writer, &expression)) return 0;
            } else if (marker->kind == TA_NUMBER_CALL) {
                if (!ta_number_argument(reader, body, &expression)) return 0;
            } else if (marker->kind == TA_MATH_CALL) {
                if (!ta_math_argument(reader, body, &expression)) return 0;
            } else if ((marker->kind != TA_FUNCTION_CALL && marker->kind != TA_PRIVATE_CALL && marker->kind != TA_REDUCER_CALL) || expression.depth != marker->base + marker->commas + 1) {
                ta_error(reader, "comma is supported only between arguments");
                return 0;
            }
            ++marker->commas;
            ++reader->position;
            expression.wants_operand = true;
        } else {
            ta_operator operator;
            if (!ta_binary(token, &operator)) break;
            while (expression.count != 0) {
                const ta_operator *top = &expression.operators[expression.count - 1];
                if (top->kind < TA_UNARY) break;
                if ((top->kind == TA_SHORT_CIRCUIT && operator.kind == TA_NULLISH) ||
                    (top->kind == TA_NULLISH && operator.kind == TA_SHORT_CIRCUIT)) {
                    ta_error(reader, "parenthesize nullish coalescing with logical operators");
                    return 0;
                }
                if (top->precedence < operator.precedence ||
                    (top->opcode == TA_NUMERIC_POWER && operator.opcode == TA_NUMERIC_POWER)) break;
                if (!ta_reduce(reader, body, &expression)) return 0;
            }
            if (operator.kind == TA_BINARY) operator.code_start = body->writer.output->length;
            if (operator.kind == TA_NULLISH) {
                if (expression.depth == 0) return 0;
                operator.base = --expression.depth;
                operator.value_type = expression.types[operator.base];
                if (!ta_start_nullish(reader, body, &operator)) return 0;
            }
            if (operator.kind == TA_SHORT_CIRCUIT) {
                if (expression.depth == 0) return 0;
                operator.value_type = expression.types[expression.depth - 1];
                if (!ta_start_logical(reader, body, &operator)) return 0;
            }
            expression.operators[expression.count++] = operator;
            expression.wants_operand = true;
            ++reader->position;
        }
    }
    while (expression.count && expression.operators[expression.count - 1].kind == TA_OPTIONAL_CHAIN)
        if (!ta_finish_optional(reader, body, &expression)) return 0;
    while (!expression.wants_operand && ta_pending_construct(&expression))
        if (!ta_begin_construct(reader, body, &expression, false)) return 0;
    if (expression.wants_operand || !ta_flush(reader, body, &expression) ||
        expression.count != 0 || expression.depth != 1) {
        ta_error(reader, "incomplete expression");
        return 0;
    }
    return expression.types[0];
}

typedef enum {
    TA_SCOPE_FUNCTION, TA_SCOPE_SWITCH, TA_SCOPE_BLOCK, TA_SCOPE_IF, TA_SCOPE_ELSE, TA_SCOPE_WHILE, TA_SCOPE_DO, TA_SCOPE_FOR, TA_SCOPE_TRY, TA_SCOPE_CATCH, TA_SCOPE_FINALLY, TA_SCOPE_NATIVE_TRY, TA_SCOPE_NATIVE_CATCH, TA_SCOPE_NATIVE_FINALLY,
} ta_scope_kind;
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
} ta_scope;

/* Recover a small exact set from a checked initializer: a declaration
 * reference, an immutable alias, or a conditional with two named arms. */
static ta_targets ta_initializer_targets(const ta_reader *reader, ta_body *body, uint32_t start)
{
    uint32_t end = reader->position;
    const ta_token *tokens = reader->source->tokens;
    if (end == start + 1) {
        ta_binding *local = ta_local(body, tokens[start].text);
        if (local) return local->targets;
    } else {
        if (end < start + 5 || !ta_is(tokens[end - 4], "?") || !ta_is(tokens[end - 2], ":"))
            return (ta_targets){0};
        for (uint32_t i = start; i < end - 4; ++i)
            if (ta_is(tokens[i], "?")) return (ta_targets){0};
        start = end - 3;
    }
    uint32_t first = ta_callable(body->program, reader->source_index, tokens[start].text);
    uint32_t second = ta_callable(body->program, reader->source_index, tokens[end - 1].text);
    if (first == UINT32_MAX || second == UINT32_MAX || ta_local(body, tokens[start].text) ||
        ta_local(body, tokens[end - 1].text)) return (ta_targets){0};
    const ta_function *a = &body->program->functions[first], *b = &body->program->functions[second];
    if (!a->code.data || !b->code.data || a->result_type != b->result_type ||
        !ta_equal((ta_bytes){a->parameter_types, a->parameter_count}, (ta_bytes){b->parameter_types, b->parameter_count}))
        return (ta_targets){0};
    return (ta_targets){(uint16_t)(first + 1), (uint16_t)(second + 1)};
}

/* Eliminate a factory call only when the initializer is exactly that direct
 * call and every reference to the result is in callee position. Checking the
 * actual argument representations at each use can still reject the plan. */
static bool ta_private_environment(ta_reader *reader, ta_body *body, uint32_t start, ta_bytes name)
{
    ta_program *p = body->program;
    ta_function *caller = body->function;
    if (body->private_disabled || body->generic_source || caller->generator) return false;
    const ta_token *tokens = reader->source->tokens;
    uint32_t end = reader->position;
    if (end < start + 3 || !ta_is(tokens[start + 1], "(") || !ta_is(tokens[end - 1], ")") ||
        ta_local(body, tokens[start].text)) return false;
    uint32_t id = ta_callable(p, reader->source_index, tokens[start].text);
    if (id == UINT32_MAX || !p->workers[id]) return false;
    uint32_t nesting = 0;
    for (uint32_t i = start + 1; i < end; ++i) {
        if (ta_is(tokens[i], "(")) ++nesting;
        if (ta_is(tokens[i], ")") && --nesting == 0 && i + 1 != end) return false;
    }
    for (uint32_t i = end; i < caller->end; ++i)
        if (ta_equal(tokens[i].text, name) && (i + 1 >= caller->end || !ta_is(tokens[i + 1], "("))) return false;
    ta_call_site *site = p->calls;
    const ta_private_worker *worker = p->workers[id];
    uint32_t argc = p->functions[id].parameter_count;
    uint32_t first = caller->parameter_count + caller->local_count;
    if (!site || site->function != id || site->operand + 2 != p->code.data + p->code.length ||
        argc + worker->captures > TA_MAX_LOCALS - first || body->binding_count >= TA_MAX_LOCALS) return false;
    /* All argument evaluation remains in the output, including side effects. */
    p->code.length -= 3;
    p->calls = site->previous;
    for (uint32_t i = 0; i < argc; ++i) caller->local_types[caller->local_count++] = TA_NUMBER;
    for (uint32_t i = argc; i > 0; --i) ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, first + i - 1);
    uint32_t homes = first + argc;
    for (uint32_t i = 0; i < worker->captures; ++i) {
        ta_capture_seed seed = worker->seeds[i];
        if (seed.argument == UINT32_MAX) ta_number_constant(&body->writer, seed.number);
        else ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, first + seed.argument);
        caller->local_types[caller->local_count++] = TA_NUMBER;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, homes + i);
    }
    body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = homes, .type = TA_FUNCTION,
        .worker = (uint16_t)(id + 1)};
    return true;
}

static bool ta_store_cell_local(ta_reader *reader, ta_body *body, ta_binding *binding)
{
    ta_function *fn = body->function;
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (slot >= TA_MAX_LOCALS) return ta_error(reader, "capture exceeds local limit");
    fn->local_types[fn->local_count++] = TA_BOOLEAN; /* Private i32 handle. */
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    binding->cell = true;
    binding->type = TA_DYNAMIC;
    binding->slot = slot;
    return true;
}

/* Inspect declarations in the script's variable environment. A nested block
 * contributes var declarations. Only direct children contribute lexicals and
 * functions. Validate every name before the first declaration becomes visible. */
static bool ta_prepare_script(ta_reader *r, ta_body *body)
{
    uint32_t first = body->binding_count, depth = 0;
    uint8_t modes[TA_MAX_LOCALS];
    for (uint32_t i = r->position; i < body->function->end; ++i) {
        ta_token name = r->source->tokens[i];
        uint32_t mode = 0;
        if (name.closure) {
            ta_lexical *fn = body->program->closures[name.closure - 1];
            if (!depth && fn->declaration) {
                mode = TA_ENV_CHECK_FUNCTION;
                name = (ta_token){.kind = TA_WORD, .text = fn->source.name};
            }
            i = fn->after - 1;
        } else if (name.function_var) mode = TA_ENV_CHECK_VAR;
        else if (!depth && name.lexical) mode = name.lexical == TA_LEXICAL_LET ? TA_ENV_CHECK_LET : TA_ENV_CHECK_CONST;
        else if (ta_is(name, "(") || ta_is(name, "[") || ta_is(name, "{")) ++depth;
        else if (ta_is(name, ")") || ta_is(name, "]") || ta_is(name, "}")) --depth;
        if (!mode) continue;
        /* These built-ins currently compile directly to instructions. Until
         * they have realm objects, a different script cannot observe a
         * replacement for the same name through normal lookup. */
        if (ta_is(name, "console") || (ta_global_type(name) >= 0 && !ta_is(name, "globalThis") &&
            !ta_is(name, "undefined") && !ta_is(name, "Infinity") && !ta_is(name, "NaN")))
            return ta_error(r, "script binding shadows a builtin without a first-class realm object");
        ta_binding *b = ta_local(body, name.text);
        if (b) {
            uint32_t slot = (uint32_t)(b - body->bindings);
            if (slot < first || mode >= TA_ENV_CHECK_LET || modes[slot] >= TA_ENV_CHECK_LET)
                return ta_error(r, "duplicate script lexical declaration");
            if (mode == TA_ENV_CHECK_FUNCTION) modes[slot] = (uint8_t)mode;
            continue;
        }
        if (body->binding_count == TA_MAX_LOCALS) return ta_error(r, "too many script bindings");
        uint32_t key;
        if (!ta_intern_string(r, body, name, &key, NULL)) return false;
        modes[body->binding_count] = (uint8_t)mode;
        b = &body->bindings[body->binding_count++];
        *b = (ta_binding){.name = name.text, .slot = key, .global = true, .writable = true,
            .type = TA_DYNAMIC, .declaration = mode >= TA_ENV_CHECK_LET ? i + 1 : UINT32_MAX};
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_environment_op(body, body->bindings[i].slot, modes[i]);
        ta_write_byte(&body->writer, TA_OP_DROP);
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        uint32_t key = body->bindings[i].slot;
        ta_environment_op(body, key, (uint32_t)modes[i] + (TA_ENV_CREATE_VAR - TA_ENV_CHECK_VAR));
        ta_write_byte(&body->writer, TA_OP_DROP);
        if (modes[i] <= TA_ENV_CHECK_FUNCTION) {
            ta_integer(&body->writer, key);
            ta_call_intrinsic(body, TA_INTRINSIC_GLOBAL_DECLARE);
        }
    }
    return true;
}

/* Instantiate var once per call, even when its statement never runs.
 * Uncaptured names live in tagged WASM locals. Closures share one cell
 * across blocks, redeclarations and loop iterations. */
static bool ta_hoist_vars(ta_reader *reader, ta_body *body, uint32_t parameter_base)
{
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    const ta_token *tokens = reader->source->tokens;
    for (uint32_t i = source->body; i < source->end; ++i) {
        ta_token name = tokens[i];
        if (name.closure) { i = body->program->closures[name.closure - 1]->after - 1; continue; }
        if (!name.function_var) continue;
        if (name.kind != TA_WORD || ta_is(name, "console"))
            return ta_error(reader, "unsupported var binding");
        ta_binding *b = ta_local(body, name.text);
        if (b && b->declaration == UINT32_MAX) continue;
        bool parameter = b && b >= body->bindings + parameter_base &&
                         b < body->bindings + parameter_base + source->parameter_count;
        if (parameter && (b->cell || b->type == TA_DYNAMIC)) {
            b->declaration = UINT32_MAX;
            continue;
        }
        if (parameter) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
            ta_box_value(body, b->type);
        } else {
            if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many function bindings");
            b = &body->bindings[body->binding_count++];
            *b = (ta_binding){.name = name.text, .writable = true};
            ta_box_value(body, TA_VOID);
        }
        b->declaration = UINT32_MAX;
        b->type = TA_DYNAMIC;
        if (ta_captured(body, name.text)) {
            ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
            if (!ta_store_cell_local(reader, body, b)) return false;
        } else {
            ta_function *fn = body->function;
            b->slot = fn->parameter_count + fn->local_count;
            if (b->slot >= TA_MAX_LOCALS) return ta_error(reader, "var exceeds local workspace");
            fn->local_types[fn->local_count++] = TA_DYNAMIC;
            ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, b->slot);
        }
    }
    return true;
}

static bool ta_var_statement(ta_reader *reader, ta_body *body)
{
    do {
        ta_bytes name;
        if (!ta_identifier(reader, &name)) return false;
        ta_binding *b = ta_local(body, name);
        if (!b || b->declaration != UINT32_MAX) return ta_error(reader, "var conflicts with a lexical binding");
        (void)ta_annotation(reader, 0, NULL);
        if (ta_take(reader, "=")) {
            if (b->cell) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
            uint8_t type = ta_compile_expression(reader, body);
            if (!type) return false;
            ta_box_value(body, type);
            ta_set_binding(body, b);
        }
    } while (ta_take(reader, ","));
    return ta_end_statement(reader);
}

/* Instantiate the enclosing block before running its statements. Functions
 * can capture an uninitialized binding. Reading or writing it throws
 * ReferenceError until its declaration executes. Block entry runs anew on each iteration. */
static bool ta_scope_bindings(ta_reader *reader, ta_body *body, bool switch_scope)
{
    const ta_function *source = body->generic_source ? body->generic_source : body->function;
    bool function_scope = reader->position == source->body;
    uint32_t first = body->binding_count, depth = 0;
    for (uint32_t i = reader->position; i < reader->source->count && i < body->function->end; ++i) {
        ta_token token = reader->source->tokens[i];
        bool declaration = token.form == TA_FORM_DECLARATION && token.closure;
        if (!depth && (declaration || token.lexical)) {
            ta_bytes name = declaration ? body->program->closures[token.closure - 1]->source.name :
                token.text;
            if (function_scope && body->function->script) {
                if (!declaration) continue;
                ta_binding *b = ta_local(body, name);
                ta_reader at = *reader;
                if (!b || !ta_emit_closure(&at, body, token.closure)) return false;
                ta_box_value(body, TA_FUNCTION);
                ta_set_binding(body, b);
                i = body->program->closures[token.closure - 1]->after - 1;
                continue;
            }
            if (!declaration && function_scope) {
                const ta_binding *local = ta_local(body, name);
                if (local && local->declaration == UINT32_MAX)
                    return ta_error(reader, "lexical declaration redeclares a var");
                for (uint32_t j = 0; j < source->parameter_count; ++j)
                    if (ta_equal(source->parameters[j], name)) return ta_error(reader, "lexical declaration redeclares a parameter");
            }
            bool early_use = false;
            for (uint32_t j = reader->position; j < i && !early_use; ++j) {
                ta_token earlier = reader->source->tokens[j];
                if (earlier.closure) j = body->program->closures[earlier.closure - 1]->after - 1;
                else early_use = earlier.identifier && ta_equal(earlier.text, name);
            }
            if ((i && reader->source->tokens[i - 1].class_declaration) || switch_scope || declaration || early_use || ta_captured(body, name) || ta_local(body, name)) {
                if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
                for (uint32_t j = first; j < body->binding_count; ++j)
                    if (ta_equal(body->bindings[j].name, name)) return ta_error(reader, "duplicate lexical binding");
                ta_binding *b = &body->bindings[body->binding_count++];
                *b = (ta_binding){.name = name, .writable = declaration || token.lexical == TA_LEXICAL_LET, .declaration = i + 1};
                ta_write_byte(&body->writer, TA_OP_I64_CONST);
                ta_write_signed64(&body->writer, ta_tag_prefix(0));
                ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
                if (!ta_store_cell_local(reader, body, b)) return false;
            }
        }
        if (token.closure) { i = body->program->closures[token.closure - 1]->after - 1; continue; }
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) {
            if (!depth) break;
            --depth;
        }
    }
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_binding *b = &body->bindings[i];
        if (b->global) continue;
        ta_token head = reader->source->tokens[b->declaration - 1];
        if (head.form != TA_FORM_DECLARATION) continue;
        ta_reader at = *reader;
        ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
        if (!ta_emit_closure(&at, body, head.closure)) return false;
        ta_box_value(body, TA_FUNCTION);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
        if (function_scope) {
            for (uint32_t j = 0; j < first; ++j)
                if (body->bindings[j].declaration == UINT32_MAX && ta_equal(b->name, body->bindings[j].name)) {
                    b->declaration = UINT32_MAX;
                    break;
                }
        }
    }
    return true;
}

static bool ta_scope_cells(ta_reader *reader, ta_body *body)
{
    return ta_scope_bindings(reader, body, false);
}

static bool ta_declarator(ta_reader *reader, ta_body *body, bool writable)
{
    ta_bytes name;
    if (!ta_identifier(reader, &name)) return false;
    ta_binding *pending = ta_local(body, name);
    bool predeclared = pending && pending->declaration == reader->position;
    if ((pending && !predeclared) ||
        ta_callable(body->program, reader->source_index, name) != UINT32_MAX ||
        ta_equal(name, ta_text("console")) ||
        (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
        return ta_error(reader, "shadowing is outside the initial profile");
    uint32_t declaration = reader->position; /* One-based binding identifier. */
    uint8_t expected = ta_annotation(reader, 0, NULL);
    const ta_token *shape = ta_declared_shape(reader, declaration, expected);
    bool inferred_local = writable && !expected;
    if (inferred_local && !body->original_intrinsics && reader->source->tokens[declaration - 1].widened) expected = TA_DYNAMIC;
    bool initialized = ta_take(reader, "=");
    if (!initialized && !writable) return ta_error(reader, "const requires an initializer");
    uint32_t start = reader->position;
    if (predeclared && !pending->global) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, pending->slot);
    uint8_t type = TA_VOID;
    if (initialized) {
        body->initializing = name;
        type = ta_compile_expression(reader, body);
        body->initializing = (ta_bytes){0};
        if (!type) return false;
        const ta_token *first = &reader->source->tokens[start];
        if (!shape && first->type_fact == TA_LITERAL_LAYOUT) {
            uint32_t tail = reader->position;
            while (tail > start + 1 && reader->source->tokens[tail - 1].kind == TA_ASSERTION) --tail;
            if (first->type_end == reader->source->tokens[tail - 1].source_end) shape = first;
        }
    }
    if (!initialized || (!expected && writable && type == TA_VOID)) expected = TA_DYNAMIC;
    if (predeclared) {
        pending->shape = shape;
        ta_box_value(body, type);
        if (pending->global) {
            ta_integer(&body->writer, pending->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_INITIALIZE_LEXICAL);
        } else ta_call_intrinsic(body, TA_INTRINSIC_CELL_INIT);
        return true;
    }
    if (ta_captured(body, name)) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many captured bindings");
        ta_binding *b = &body->bindings[body->binding_count++];
        *b = (ta_binding){.name = name, .writable = writable, .shape = shape};
        ta_box_value(body, type);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        return ta_store_cell_local(reader, body, b);
    }
    if (!writable && !expected && type == TA_FUNCTION && ta_private_environment(reader, body, start, name))
        return true;
    if (expected == TA_DYNAMIC) { ta_box_value(body, type); type = TA_DYNAMIC; }
    if (type != TA_DYNAMIC && type != TA_NUMBER && type != TA_BOOLEAN && type != TA_BIGINT && type != TA_NULL && type != TA_STRING && type != TA_SYMBOL && !ta_object_type(type))
        return ta_error(reader, "local must hold a Number, BigInt, boolean, string or null");
    if (expected != 0 && expected != type) return ta_error(reader, "local initializer type mismatch");
    ta_function *function = body->function;
    if (function->local_count >= TA_MAX_LOCALS - function->parameter_count)
        return ta_error(reader, "too many function locals");
    uint32_t slot = function->parameter_count + function->local_count;
    function->local_types[function->local_count++] = type;
    ta_targets targets = {0};
    if (!writable && type == TA_FUNCTION) targets = ta_initializer_targets(reader, body, start);
    if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many lexical bindings");
    body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = slot, .type = type, .writable = writable, .targets = targets, .shape = shape,
        .declaration = inferred_local ? declaration : 0};
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, slot);
    return true;
}

static bool ta_declare(ta_reader *reader, ta_body *body, bool writable)
{
    do {
        if (!ta_declarator(reader, body, writable)) return false;
    } while (ta_take(reader, ","));
    return ta_end_statement(reader);
}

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
    if (!valid) return ta_error(reader, "invalid string literal");
    if (!stored) return ta_error(reader, "literal data workspace exhausted");
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)start);
    ta_write_byte(&body->writer, TA_OP_I32_CONST);
    ta_write_signed(&body->writer, (int32_t)(body->program->data.length - start));
    return true;
}

static bool ta_log(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, ".") || !ta_expect(reader, "log") || !ta_expect(reader, "(")) return false;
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
        else if (type != TA_NUMBER)
            return ta_error(reader, "console.log accepts one Number, BigInt, or string");
    }
    if (!ta_expect(reader, ")")) return false;
    ta_call_intrinsic(body, capability);
    return ta_end_statement(reader);
}

typedef struct { ta_binding *binding; uint8_t opcode; } ta_assignment_operation;

static bool ta_assignment_opcode(ta_token token, uint8_t *opcode)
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
    };
    for (unsigned i = 0; i < sizeof operators / sizeof operators[0]; ++i) {
        if (!ta_is(token, operators[i].text)) continue;
        *opcode = operators[i].opcode;
        return true;
    }
    return false;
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
        } else ta_set_binding(body, binding);
        return ta_end_statement(reader);
    }
    if (ta_bitwise_operator(opcode)) {
        if (ta_emit_bits(body, opcode, binding->type, type, right_start) != binding->type)
            return ta_widen_binding(reader, body, binding, "bitwise assignment type mismatch");
        ta_set_binding(body, binding);
        return ta_end_statement(reader);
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
    ta_set_binding(body, binding);
    return ta_end_statement(reader);
}

/* The value and kind are on the operand stack, in that order. A handler
 * owns its pair of locals across every yield or effect in its finalizer. */
static void ta_transfer_completion(ta_body *body)
{
    ta_cleanup *target = body->cleanup;
    if (target != NULL) {
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, target->kind);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, target->value);
        ta_index_instruction(&body->writer, TA_OP_BR, body->labels - target->label);
    } else {
        ta_call_intrinsic(body, TA_INTRINSIC_GENERATOR_COMPLETE);
        ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
    }
}

/* Typed return locals keep references alive while finally runs and preserve
 * the caller ABI without boxing numeric returns. Nested finalizers forward
 * the pending result through the same path as a source return. */
static bool ta_ordinary_return(ta_reader *reader, ta_body *body, uint8_t type)
{
    ta_cleanup *cleanup = body->cleanup;
    if (!cleanup) {
        if (body->lexical && body->lexical->source.callable_kind == TA_JS_DERIVED) {
            ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, ta_local(body, ta_text("this"))->slot);
            ta_call_intrinsic(body, TA_INTRINSIC_DERIVED_RESULT);
        }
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

static bool ta_simple_statement(ta_reader *reader, ta_body *body)
{
    if (ta_peek(reader).kind == TA_OVERLOAD) { ++reader->position; return true; }
    if (ta_peek(reader).type_fact == TA_TS_DECLARATION) {
        reader->position = ta_token_at_byte(reader, ta_peek(reader).type_end);
        return true;
    }
    if (ta_take(reader, ";")) return true;
    if (ta_take(reader, "debugger")) return ta_end_statement(reader);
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
    if (!ta_module_name(body->program, reader->source_index, ta_peek(reader).text) && ta_take(reader, "console")) return ta_log(reader, body);
    if (ta_take(reader, "throw")) {
        if (ta_line_break(reader)) return ta_error(reader, "line break after throw");
        uint8_t type = ta_compile_expression(reader, body);
        if (!type) return false;
        if (!body->function->generator) {
            ta_box_value(body, type);
            body->program->exception_tag = true;
            ta_index_instruction(&body->writer, TA_OP_THROW, 0);
            return ta_end_statement(reader);
        }
        if (type != TA_NUMBER) return ta_error(reader, "generator completion requires a number");
        ta_integer(&body->writer, TA_TINYSCRIPT_THROW);
        ta_transfer_completion(body);
        return ta_end_statement(reader);
    }
    if (ta_take(reader, "return")) {
        if (body->function->script || (body->lexical && body->lexical->static_block)) return ta_error(reader, "return outside a function");
        bool empty = ta_line_break(reader) || ta_is(ta_peek(reader), ";") || ta_is(ta_peek(reader), "}");
        uint8_t type = empty ? TA_VOID : ta_compile_expression(reader, body);
        if (type == 0) return false;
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
        if (!body->function->generator) {
            if (!ta_ordinary_return(reader, body, type)) return false;
        } else if (body->cleanup == NULL) {
            ta_write_byte(&body->writer, TA_OP_RETURN);
        } else {
            if (type == TA_VOID) ta_number_constant(&body->writer, 0);
            else if (type == TA_BOOLEAN) ta_write_byte(&body->writer, TA_OP_F64_CONVERT_I32_S);
            else if (type != TA_NUMBER) return ta_error(reader, "managed generator completion is unsupported");
            ta_integer(&body->writer, empty ? TA_RETURN_EMPTY : TA_TINYSCRIPT_RETURN);
            ta_transfer_completion(body);
        }
        return ta_end_statement(reader);
    }
    ta_binding location;
    ta_binding *binding = ta_resolve_value(reader, body, ta_peek(reader).text, &location);
    if (!binding && head.identifier && reader->position + 1 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 1], "=") &&
        ta_callable(body->program, reader->source_index, head.text) == UINT32_MAX &&
        (ta_global_type(head) < 0 || ta_is(head, "globalThis") || ta_is(head, "NaN") ||
         ta_is(head, "undefined") || ta_is(head, "Infinity"))) {
        /* Resolve before the RHS. It may add the missing property or throw;
         * PutValue must still use the original reference. */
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
        return ta_end_statement(reader);
    }
    if (head.identifier && reader->position + 1 < reader->source->count) {
        uint8_t opcode;
        if (ta_assignment_opcode(reader->source->tokens[reader->position + 1], &opcode)) {
            if (!binding) {
                if (!opcode) return ta_error(reader, "unsupported assignment target");
                if (!ta_global_update_target(reader, body, head, &location)) return false;
                binding = &location;
            }
            return ta_assignment(reader, body, (ta_assignment_operation){binding, opcode});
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
    uint8_t type = ta_compile_expression(reader, body);
    if (type == 0) return false;
    if (type != TA_VOID) ta_write_byte(&body->writer, TA_OP_DROP);
    return ta_end_statement(reader);
}

static void ta_empty_block(ta_writer *writer, uint8_t opcode)
{
    ta_write_byte(writer, opcode);
    ta_write_byte(writer, TA_VOID);
}

static void ta_open_label(ta_body *body, uint8_t opcode)
{
    ta_empty_block(&body->writer, opcode);
    ++body->labels;
}

static void ta_close_label(ta_body *body)
{
    ta_write_byte(&body->writer, TA_OP_END);
    --body->labels;
}

static void ta_exit_loop(ta_body *body, bool stop)
{
    if (stop) body->loop->breaks = true;
    uint32_t label = stop ? body->loop->stop : body->loop->next;
    ta_cleanup *cleanup = body->cleanup;
    if (cleanup != NULL && cleanup->label > label) {
        if (stop) cleanup->breaks = true;
        else cleanup->continues = true;
        ta_integer(&body->writer, stop ? TA_BREAK_LOOP : TA_CONTINUE_LOOP);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, cleanup->kind);
        label = cleanup->label;
    }
    ta_index_instruction(&body->writer, TA_OP_BR, body->labels - label);
}

static void ta_forward_loop_exit(ta_body *body, const ta_cleanup *cleanup, bool stop)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
    ta_integer(&body->writer, stop ? TA_BREAK_LOOP : TA_CONTINUE_LOOP);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_exit_loop(body, stop);
    ta_close_label(body);
}

static bool ta_condition(ta_reader *reader, ta_body *body)
{
    if (!ta_expect(reader, "(")) return false;
    uint8_t type = ta_compile_expression(reader, body);
    if (!ta_truth(reader, body, type)) return false;
    return ta_expect(reader, ")");
}

/* Built-in arrays and strings have no iterator return hook. The two
 * iterator slots can live directly in the frame and survive a yield.
 * No IteratorResult objects escape this loop. */
static bool ta_for_of(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    bool shared = ta_take(reader, "var");
    bool writable = shared || ta_take(reader, "let");
    if (!writable && !ta_expect(reader, "const")) return false;
    ta_bytes name;
    if (!ta_identifier(reader, &name) || !ta_expect(reader, "of")) return false;
    ta_binding *hoisted = ta_local(body, name);
    if ((shared ? (!hoisted || hoisted->declaration != UINT32_MAX) : hoisted != NULL) || ta_callable(body->program, reader->source_index, name) != UINT32_MAX ||
        ta_equal(name, ta_text("console")) || (body->function->arguments_main && ta_equal(name, body->function->parameters[0])))
        return ta_error(reader, "shadowing is outside the initial profile");
    if (!shared) body->initializing = name;
    uint8_t type = ta_compile_expression(reader, body);
    body->initializing = (ta_bytes){0};
    if (!ta_expect(reader, ")")) return false;
    bool indexed = type == TA_ARRAY || type == TA_STRING;
    if (!indexed && type != TA_ITERATOR && type != TA_DYNAMIC && !ta_collection_type(type))
        return ta_error(reader, "for-of requires an iterable");
    if (!indexed && type != TA_ITERATOR) {
        ta_box_value(body, type);
        ta_integer(&body->writer, TA_ITER_DEFAULT);
        ta_call_intrinsic(body, TA_INTRINSIC_ITER_MAKE);
    }
    ta_function *fn = body->function;
    unsigned receiver = fn->parameter_count + fn->local_count;
    if (receiver > TA_MAX_LOCALS - (indexed ? 3u : 2u)) return ta_error(reader, "for-of exceeds local limit");
    unsigned index = receiver + 1, value = receiver + (indexed ? 2 : 1);
    uint8_t value_type = type == TA_STRING ? TA_STRING : TA_DYNAMIC;
    fn->local_types[fn->local_count++] = indexed ? type : TA_ITERATOR;
    if (indexed) fn->local_types[fn->local_count++] = TA_NUMBER;
    fn->local_types[fn->local_count++] = value_type;
    if (!shared) {
        if (body->binding_count >= TA_MAX_LOCALS) return ta_error(reader, "too many loop bindings");
        body->bindings[body->binding_count++] = (ta_binding){.name = name, .slot = value, .type = value_type, .writable = writable};
    }
    scope->body_bindings = body->binding_count;
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, receiver);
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
    } else ta_loop_iterator_value(body, receiver, value);
    if (shared) {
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

static bool ta_for_start(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    if (!ta_expect(reader, "(")) return false;
    if ((ta_is(ta_peek(reader), "let") || ta_is(ta_peek(reader), "const") || ta_is(ta_peek(reader), "var")) && reader->position + 2 < reader->source->count &&
        ta_is(reader->source->tokens[reader->position + 2], "of")) return ta_for_of(reader, body, scope);
    ta_token head = ta_peek(reader);
    if ((ta_is(head, "let") || ta_is(head, "const")) && head.statement_end) {
        ta_tokens header = *reader->source;
        header.count = ta_token_at_byte(reader, head.statement_end);
        ta_reader declarations = *reader;
        declarations.source = &header;
        if (!ta_scope_cells(&declarations, body)) return false;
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
        if (!ta_truth(reader, body, ta_compile_expression(reader, body)) || !ta_expect(reader, ";")) return false;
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

static uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset)
{
    uint32_t lo = reader->position, hi = reader->source->count;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (reader->source->tokens[mid].offset < offset) lo = mid + 1;
        else hi = mid;
    }
    return lo;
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
    uint8_t discriminant = ta_compile_expression(reader, body);
    if (!discriminant || !ta_expect(reader, ")") || !ta_expect(reader, "{")) return false;
    bool number = discriminant == TA_NUMBER;
    ta_reader at = *reader;
    uint32_t cases = 0, fallback = UINT32_MAX;
    ta_switch_keys keys = {.low = INT32_MAX, .high = INT32_MIN, .possible = number || discriminant == TA_DYNAMIC};
    while (ta_peek(&at).case_colon) {
        ta_token clause = ta_peek(&at);
        if (cases == TA_MAX_LOCALS) return ta_error(&at, "too many switch clauses");
        if (ta_is(clause, "default")) {
            if (fallback != UINT32_MAX) return ta_error(&at, "duplicate default clause");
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
        code->data[start + 1] < TA_MAX_LOCALS) {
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
            uint8_t type = ta_compile_expression(&selector, body);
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
        if (!body->function->generator) {
            body->program->exception_tag = true;
            scope->kind = TA_SCOPE_NATIVE_TRY;
            if (!scope->try_clauses) return ta_error(reader, "try requires catch or finally");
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
            if (scope->try_clauses & TA_HAS_CATCH) ta_open_try(body);
            return true;
        }
        ta_function *function = body->function;
        uint32_t slot = function->parameter_count + function->local_count;
        if (slot > TA_MAX_LOCALS - 2) return ta_error(reader, "generator cleanup exceeds local limit");
        function->local_types[function->local_count++] = TA_NUMBER;
        function->local_types[function->local_count++] = TA_BOOLEAN;
        scope->kind = TA_SCOPE_TRY;
        ta_open_label(body, TA_OP_BLOCK);
        scope->cleanup = (ta_cleanup){.parent = body->cleanup, .label = body->labels, .value = slot, .kind = slot + 1};
        ta_integer(&body->writer, TA_TINYSCRIPT_NEXT);
        ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, scope->cleanup.kind);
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
    if (ta_take(reader, "(")) {
        ta_bytes name;
        if (!ta_identifier(reader, &name) || !ta_expect(reader, ")")) return false;
        if (ta_equal(name, ta_text("console"))) return ta_error(reader, "catch binding shadows host capability");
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

static bool ta_start_catch(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    /* An abrupt completion inside the catch skips its remaining statements
     * and enters its finally. It must never enter the same catch twice. */
    ta_open_label(body, TA_OP_BLOCK);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, scope->cleanup.kind);
    ta_integer(&body->writer, TA_TINYSCRIPT_THROW);
    ta_write_byte(&body->writer, TA_OP_I32_EQ);
    ta_open_label(body, TA_OP_IF);
    ta_integer(&body->writer, TA_TINYSCRIPT_NEXT);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_SET, scope->cleanup.kind);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, scope->cleanup.value);
    if (!ta_catch_parameter(reader, body, TA_NUMBER)) return false;
    scope->kind = TA_SCOPE_CATCH;
    scope->first_returns = scope->returns;
    scope->returns = false;
    return ta_expect(reader, "{") && ta_scope_cells(reader, body);
}

static void ta_forward_completion(ta_body *body, const ta_cleanup *cleanup)
{
    if (cleanup->breaks) ta_forward_loop_exit(body, cleanup, true);
    if (cleanup->continues) ta_forward_loop_exit(body, cleanup, false);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
    ta_open_label(body, TA_OP_IF);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->value);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, cleanup->kind);
    ta_transfer_completion(body);
    ta_close_label(body);
}

static bool ta_block_end(ta_reader *reader, ta_body *body, ta_scope *scope)
{
    body->binding_count = scope->binding_count;
    if (scope->kind == TA_SCOPE_NATIVE_TRY && (scope->try_clauses & TA_HAS_CATCH)) {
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
        ta_cleanup *cleanup = &scope->cleanup;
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
        scope->returns = scope->returns || scope->first_returns;
        scope->kind = TA_SCOPE_FUNCTION;
        return true;
    }
    if (scope->kind == TA_SCOPE_TRY || scope->kind == TA_SCOPE_CATCH) {
        ta_close_label(body);
        if (scope->kind == TA_SCOPE_TRY && ta_take(reader, "catch"))
            return ta_start_catch(reader, body, scope);
        if (scope->kind == TA_SCOPE_CATCH) {
            ta_close_label(body);
            scope->returns = scope->first_returns && scope->returns;
        }
        body->cleanup = scope->cleanup.parent;
        if (scope->kind == TA_SCOPE_CATCH && !ta_is(ta_peek(reader), "finally")) {
            ta_forward_completion(body, &scope->cleanup);
            scope->kind = TA_SCOPE_FUNCTION;
            return true;
        }
        if (!ta_expect(reader, "finally") || !ta_expect(reader, "{")) return false;
        ta_open_label(body, TA_OP_BLOCK);
        scope->kind = TA_SCOPE_FINALLY;
        scope->first_returns = scope->returns;
        scope->returns = false;
        return ta_scope_cells(reader, body);
    }
    if (scope->kind == TA_SCOPE_FINALLY) {
        ta_close_label(body);
        ta_forward_completion(body, &scope->cleanup);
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
    ta_close_label(body);
    scope->returns = scope->returns && (scope->kind == TA_SCOPE_BLOCK ||
                                       (scope->kind == TA_SCOPE_ELSE && scope->first_returns));
    scope->kind = TA_SCOPE_FUNCTION;
    return true;
}

static bool ta_compile_scopes(ta_reader *reader, ta_body *body, ta_scope *scopes)
{
    uint32_t depth = 1;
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
    for (uint32_t i = first; i < body->binding_count; ++i) {
        ta_binding *b = &body->bindings[i];
        if (b->cell || !ta_captured(body, b->name)) continue;
        if (b->type != TA_VOID) ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, b->slot);
        ta_box_value(body, b->type);
        ta_call_intrinsic(body, TA_INTRINSIC_CELL_NEW);
        if (!ta_store_cell_local(reader, body, b)) return false;
    }
    if (lexical && lexical->expression) {
        ta_tokens limited = *reader->source;
        limited.count = source->end;
        ta_reader at = *reader;
        at.source = &limited;
        uint8_t type = ta_compile_expression(&at, body);
        if (!type || at.position != limited.count) return ta_error(reader, "unsupported arrow expression");
        ta_box_value(body, type);
        ta_close_label(body);
        return !body->writer.failed;
    }
    if (function->script) {
        if (!ta_prepare_script(reader, body)) return false;
    } else if (!ta_hoist_vars(reader, body, parameter_base)) return false;
    if (!ta_scope_cells(reader, body)) return false;
    bool complete = false;
    while (reader->position < function->end || (scopes[depth - 1].single && complete)) {
        if (scopes[depth - 1].single ? complete : ta_take(reader, "}")) {
            if (depth < 2 || !ta_block_end(reader, body, &scopes[depth - 1])) return false;
            complete = scopes[depth - 1].kind == TA_SCOPE_FUNCTION;
            if (complete) {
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
        if (scopes[depth - 1].single && (ta_is(ta_peek(reader), "const") || ta_is(ta_peek(reader), "let")))
            return ta_error(reader, "lexical declarations require a block here");
        if (ta_is(ta_peek(reader), "break") || ta_is(ta_peek(reader), "continue")) {
            bool stop = ta_is(ta_peek(reader), "break");
            if (!body->loop || (!stop && !body->loop->next)) return ta_error(reader, "branch has no enclosing target");
            ++reader->position;
            ta_exit_loop(body, stop);
            if (!ta_end_statement(reader)) return false;
            continue;
        }
        ta_scope scope = {.kind = TA_SCOPE_FUNCTION};
        if (!ta_block_start(reader, body, &scope)) return false;
        if (scope.kind != TA_SCOPE_FUNCTION && scope.kind != TA_SCOPE_SWITCH && !scope.single && !ta_scope_cells(reader, body)) return false;
        if (scope.kind == TA_SCOPE_FUNCTION) {
            bool returns = ta_is(ta_peek(reader), "return") || ta_is(ta_peek(reader), "throw");
            if (!ta_simple_statement(reader, body)) return false;
            scopes[depth - 1].returns = scopes[depth - 1].returns || returns;
        } else {
            if (depth == TA_MAX_LOCALS) return ta_error(reader, "too many nested blocks");
            complete = false;
            scopes[depth] = scope;
            if (scope.kind == TA_SCOPE_TRY || (scope.kind == TA_SCOPE_NATIVE_TRY && (scope.try_clauses & TA_HAS_FINALLY)))
                body->cleanup = &scopes[depth].cleanup;
            if (scope.kind == TA_SCOPE_SWITCH) body->loop = &scopes[depth].loop;
            if (scope.kind == TA_SCOPE_WHILE || scope.kind == TA_SCOPE_DO || scope.kind == TA_SCOPE_FOR) {
                uint32_t width = scope.kind == TA_SCOPE_WHILE ? 2u : 3u;
                scopes[depth].loop = (ta_loop){.parent = body->loop, .stop = body->labels - width + 1, .next = body->labels};
                body->loop = &scopes[depth].loop;
            }
            ++depth;
        }
    }
    if (depth != 1) return ta_error(reader, "unfinished block");
    if (function->result_type != TA_VOID) {
        if (scopes[0].returns) ta_write_byte(&body->writer, TA_OP_UNREACHABLE);
        else if (derived) ta_get_binding(body, ta_local(body, ta_text("this")));
        else if (function->result_type == TA_DYNAMIC) ta_box_value(body, TA_VOID);
        else if (function->infer_result) {
            body->widen_result = true;
            return false;
        } else return ta_error(reader, "scalar function must return a value on all normal paths");
    }
    ta_close_label(body);
    return !body->writer.failed;
}

static bool ta_compile_body(ta_reader *reader, ta_body *body)
{
    const ta_body entry = *body;
    const ta_reader first = *reader;
    ta_program *program = body->program;
    ta_emission_mark mark = ta_mark_emission(body);
    uint8_t result_type = body->function->result_type;
    uint8_t assumptions[TA_MAX_FUNCTIONS];
    ta_copy(assumptions, program->assumed_results, sizeof assumptions);
    for (;;) {
        ta_scope scopes[TA_MAX_LOCALS] = {{.kind = TA_SCOPE_FUNCTION}};
        bool ok = ta_compile_scopes(reader, body, scopes);
        body->cleanup = NULL;
        body->loop = NULL;
        if (ok || !body->widen_local) return ok;
        /* Discard the speculative body. The declaration keeps its new fact,
         * so each mutable binding can cause at most one retry. */
        ta_restore_emission(body, &mark);
        ta_copy(program->assumed_results, assumptions, sizeof assumptions);
        body->function->result_type = result_type;
        *reader = first;
        *body = entry;
    }
}

/* Recognize factories which only bind scalar inputs and return one closure.
 * Resolve each capture to its original argument or constant. Other factory
 * bodies keep their ordinary allocation, control flow and escape semantics. */
static ta_lexical *ta_factory_seeds(const ta_program *p, const ta_function *fn, ta_capture_seed *seeds)
{
    if (fn->result_type != TA_FUNCTION || !p->closure_count) return NULL;
    const ta_token *tokens = p->sources[fn->source].tokens;
    ta_bytes names[TA_MAX_LOCALS];
    ta_capture_seed bindings[TA_MAX_LOCALS];
    uint32_t count = fn->parameter_count;
    for (uint32_t i = 0; i < count; ++i) {
        if (fn->parameter_types[i] != TA_NUMBER) return NULL;
        names[i] = fn->parameters[i];
        bindings[i] = (ta_capture_seed){.argument = i};
    }
    uint32_t at = fn->body;
    while (at + 4 < fn->end && (ta_is(tokens[at], "let") || ta_is(tokens[at], "const"))) {
        if (count == TA_MAX_LOCALS || !ta_is(tokens[at + 2], "=") || !ta_is(tokens[at + 4], ";")) return NULL;
        ta_token value = tokens[at + 3];
        ta_capture_seed seed = {.argument = UINT32_MAX};
        if (value.kind == TA_LITERAL_NUMBER) {
            if (!ta_parse_number(value.text, TA_NUMBER_SOURCE, &seed.number)) return NULL;
        } else {
            uint32_t j = 0;
            while (j < count && !ta_equal(names[j], value.text)) ++j;
            if (j == count) return NULL;
            seed = bindings[j];
        }
        names[count] = tokens[at + 1].text;
        bindings[count++] = seed;
        at += 5;
    }
    if (at + 1 >= fn->end || !ta_is(tokens[at], "return") || !tokens[at + 1].closure) return NULL;
    ta_lexical *site = p->closures[tokens[at + 1].closure - 1];
    if (!site->arrow || !site->capture_count || site->capture_count + site->source.parameter_count > TA_MAX_PARAMETERS ||
        (site->after != fn->end && (site->after + 1 != fn->end || !ta_is(tokens[site->after], ";")))) return NULL;
    for (uint32_t i = 0; i < site->capture_count; ++i) {
        uint32_t j = 0;
        while (j < count && !ta_equal(names[j], site->captures[i].name)) ++j;
        if (j == count) return NULL;
        seeds[i] = bindings[j];
    }
    return site;
}

/* Lower the candidate with the existing numeric compiler, in isolation.
 * Keep it only if emission proves that every instruction is scalar and local.
 * Generic code remains available for escaped, mixed-type or suspended calls. */
static void ta_prepare_worker(ta_compilation *compilation, ta_program *p, uint32_t factory)
{
    ta_private_worker worker = {0};
    ta_lexical *site = ta_factory_seeds(p, &p->functions[factory], worker.seeds);
    if (!site) return;
    ta_function *fn = &worker.code;
    const ta_function *source = &site->source;
    worker.arguments = source->parameter_count;
    worker.captures = site->capture_count;
    fn->source = source->source;
    fn->body = source->body;
    fn->end = source->end;
    fn->parameter_count = worker.arguments + worker.captures;
    fn->infer_result = true;
    fn->result_type = TA_VOID;
    for (uint32_t i = 0; i < fn->parameter_count; ++i) {
        fn->parameter_types[i] = TA_NUMBER;
        fn->parameters[i] = i < worker.arguments ? source->parameters[i] : site->captures[i - worker.arguments].name;
    }
    const ta_tokens *tokens = &p->sources[fn->source];
    /* Each child closure, nonlocal call or this-reference needs its original
     * lexical environment. Keep those on the general implementation. */
    for (uint32_t i = fn->body; i < fn->end; ++i) {
        ta_token t = tokens->tokens[i];
        if (t.closure || ta_is(t, "this") || (t.kind == TA_WORD && i + 1 < fn->end &&
            ta_is(tokens->tokens[i + 1], "(") && ta_callable(p, fn->source, t.text) != UINT32_MAX)) return;
    }
    ta_compilation trial = *compilation;
    ta_tinyscript_diagnostic diagnostic = {0};
    trial.diagnostic = &diagnostic;
    ta_reader reader = {&trial, tokens, fn->source, fn->body};
    ta_body body = {.function = fn, .owner = UINT32_MAX, .program = p, .private_disabled = true, .writer = {&p->code, false}};
    ta_emission_mark mark = ta_mark_emission(&body);
    bool ok;
    if (site->expression) {
        ta_tokens limited = *tokens;
        limited.count = fn->end;
        reader.source = &limited;
        fn->result_type = ta_compile_expression(&reader, &body);
        ok = reader.position == fn->end;
        ta_write_byte(&body.writer, TA_OP_RETURN);
        ta_write_byte(&body.writer, TA_OP_UNREACHABLE);
        ta_write_byte(&body.writer, TA_OP_END);
    } else ok = ta_compile_body(&reader, &body);
    fn->code = (ta_bytes){p->code.data + mark.code_length, p->code.length - mark.code_length};
    ok = ok && !body.writer.failed && trial.status == TA_TINYSCRIPT_OK &&
        (fn->result_type == TA_NUMBER || fn->result_type == TA_BOOLEAN) && ta_inline_branch_body(fn, 0);
    uint32_t locals = fn->local_count;
    ta_restore_emission(&body, &mark);
    if (!ok) return;
    fn->local_count = locals;
    ta_private_worker *saved = ta_allocate(p->scratch, sizeof *saved + fn->code.length, _Alignof(ta_private_worker));
    if (!saved) return;
    *saved = worker;
    uint8_t *bytes = (uint8_t *)(saved + 1);
    ta_copy(bytes, fn->code.data, fn->code.length);
    saved->code.code.data = bytes;
    p->workers[factory] = saved;
}

/* Keep the ordinary, writable-realm implementation as the fallback. A
 * numeric body which cannot call into guest or host code can check all its
 * intrinsic callees at entry and keep loop locals in scalar WASM registers.
 * The realm rejects host mutation during a running or fuel-paused call. */
static void ta_version_intrinsic_kernel(ta_reader *reader, ta_body *generic, size_t start)
{
    const ta_function *fn = generic->function;
    if (fn->generator || fn->script || generic->lexical || fn->arguments_main || !generic->saw_return) return;
    for (uint32_t i = 0; i < fn->parameter_count; ++i)
        if (fn->parameter_types[i] != TA_NUMBER && fn->parameter_types[i] != TA_BOOLEAN) return;
    enum { methods = sizeof ta_math_methods / sizeof ta_math_methods[0] };
    const ta_token *names[methods] = {0}, *conversions[TA_CTOR_COUNT] = {0};
    bool found = false;
    for (uint32_t i = fn->body; i + 1 < fn->end; ++i) {
        const ta_token *t = &reader->source->tokens[i];
        if (t->closure) return;
        if (ta_is(t[1], "(")) {
            unsigned slot = ta_is(t[0], "Boolean") ? TA_CTOR_BOOLEAN : ta_is(t[0], "Number") ? TA_CTOR_NUMBER :
                ta_is(t[0], "BigInt") ? TA_CTOR_BIGINT : ta_is(t[0], "String") ? TA_CTOR_STRING : 0;
            if (slot) { conversions[slot] = t; found = true; }
        }
        if (i + 3 >= fn->end) continue;
        if (!ta_is(t[0], "Math") || !ta_is(t[1], ".") || !ta_is(t[3], "(")) continue;
        unsigned index = ta_math_method(t[2]);
        if (index < methods && ta_math_methods[index].kind != TA_MATH_HOST) {
            found = true;
            names[index] = &t[2];
        }
    }
    if (!found) return;

    ta_function accelerated = *fn;
    accelerated.infer_result = false;
    ta_program *p = generic->program;
    ta_compilation trial = *reader->compilation;
    ta_tinyscript_diagnostic diagnostic = {0};
    trial.diagnostic = &diagnostic;
    ta_reader at = {&trial, reader->source, fn->source, fn->body};
    ta_body fast = {.function = &accelerated, .owner = generic->owner, .program = p,
        .private_disabled = generic->private_disabled, .writer = {&p->code, false}};
    ta_emission_mark mark = ta_mark_emission(&fast);
    bool had_exception = p->exception_tag, first = true;
    uint8_t assumptions[TA_MAX_FUNCTIONS];
    ta_copy(assumptions, p->assumed_results, sizeof assumptions);
    for (unsigned i = 0; i < methods + TA_CTOR_COUNT; ++i) {
        const ta_token *name = i < methods ? names[i] : conversions[i - methods];
        if (!name) continue;
        uint32_t offset;
        if (!ta_intern_string(&at, &fast, *name, &offset, NULL)) goto discard;
        ta_integer(&fast.writer, offset);
        ta_call_intrinsic(&fast, i < methods ? TA_INTRINSIC_MATH_ORIGINAL : TA_INTRINSIC_CONSTRUCTOR_ORIGINAL);
        if (!first) ta_write_byte(&fast.writer, TA_OP_I32_AND);
        first = false;
    }
    ta_empty_block(&fast.writer, TA_OP_IF);
    fast.original_intrinsics = true;
    if (!ta_compile_body(&at, &fast) || fast.effectful || p->calls != mark.calls || fast.writer.failed ||
        p->code.data[p->code.length - 2] != TA_OP_UNREACHABLE) goto discard;

    /* The fast body's final END closes the guard. Move that whole prefix
     * ahead of the generic body and relocate its existing direct calls. */
    size_t width = p->code.length - mark.code_length;
    size_t scratch = p->scratch->used;
    uint8_t *prefix = ta_allocate(p->scratch, width, 1);
    if (!prefix) goto discard;
    ta_copy(prefix, p->code.data + mark.code_length, width);
    for (size_t i = mark.code_length; i > start; --i) p->code.data[i - 1 + width] = p->code.data[i - 1];
    ta_copy(p->code.data + start, prefix, width);
    p->scratch->used = scratch;
    for (ta_call_site *site = p->calls; site && site->operand >= p->code.data + start; site = site->previous)
        site->operand += width;
    ta_copy(generic->function->local_types, accelerated.local_types, sizeof accelerated.local_types);
    generic->function->local_count = accelerated.local_count;
    return;
discard:
    ta_restore_emission(&fast, &mark);
    p->exception_tag = had_exception;
    ta_copy(p->assumed_results, assumptions, sizeof assumptions);
}

typedef struct { uint32_t index; uint32_t position; } ta_pending_body;

/* Infer unannotated results before compiling callers. The work list keeps
 * module traversal off the C stack. A call back into an active body retains
 * its assumed representation and is checked when that body finishes. */
static bool ta_compile_program(ta_compilation *compilation, ta_program *program)
{
    ta_pending_body pending[TA_MAX_FUNCTIONS];
    bool active[TA_MAX_FUNCTIONS] = {false};
    for (uint32_t root = 0; root < program->function_count; ++root) {
        if (program->functions[root].code.data != NULL || root + 1 == program->start_function) continue;
        pending[0] = (ta_pending_body){root, program->functions[root].body};
        active[root] = true;
        uint32_t depth = 1;
        while (depth != 0) {
            ta_pending_body *entry = &pending[depth - 1];
            ta_function *function = &program->functions[entry->index];
            const ta_tokens *source = &program->sources[function->source];
            uint32_t dependency = UINT32_MAX;
            while (entry->position + 1 < function->end) {
                uint32_t at = entry->position++;
                ta_token token = source->tokens[at];
                if (token.closure) {
                    entry->position = program->closures[token.closure - 1]->after;
                    continue;
                }
                /* A property access accepts an arbitrary receiver. Inferring a
                 * numeric export ABI here would reject records at the host
                 * boundary just because Number also has prototype methods. */
                if (function->inferred_parameters && token.identifier &&
                    (ta_is(source->tokens[at + 1], ".") || ta_is(source->tokens[at + 1], "["))) {
                    for (uint32_t j = 0; j < function->parameter_count; ++j) {
                        if ((function->inferred_parameters & (1u << j)) && ta_equal(token.text, function->parameters[j]))
                            function->parameter_types[j] = TA_DYNAMIC;
                    }
                }
                if (token.kind != TA_WORD || !ta_is(source->tokens[at + 1], "(") ||
                    (at > function->body && ta_is(source->tokens[at - 1], "."))) continue;
                uint32_t target = ta_callable(program, function->source, token.text);
                if (target != UINT32_MAX && (program->functions[target].infer_result || program->functions[target].inferred_parameters) &&
                    program->functions[target].code.data == NULL && !active[target]) {
                    dependency = target;
                    break;
                }
            }
            if (dependency != UINT32_MAX) {
                active[dependency] = true;
                pending[depth++] = (ta_pending_body){dependency, program->functions[dependency].body};
                continue;
            }
            ta_reader reader = {compilation, source, function->source, function->body};
            ta_body body = {.function = function, .owner = entry->index, .program = program, .writer = {&program->code, false}};
            size_t start = program->code.length;
            if (function->generator && function->result_type != TA_DYNAMIC && ta_wasm_type(function->result_type) != function->result_type)
                return ta_error(&reader, "generator completion currently requires a scalar result");
            ta_emission_mark start_body = ta_mark_emission(&body);
            bool private_disabled = false;
            uint8_t previous_assumptions[TA_MAX_FUNCTIONS];
            ta_copy(previous_assumptions, program->assumed_results, sizeof previous_assumptions);
            while (!ta_compile_body(&reader, &body)) {
                if (body.retry_private && !private_disabled) private_disabled = true;
                else if (body.widen_result) {
                    function->result_type = TA_DYNAMIC;
                    function->infer_result = false;
                } else if (function->inferred_parameters && !function->generator &&
                           compilation->status == TA_TINYSCRIPT_UNSUPPORTED) {
                    /* A JS callback may receive a record or array, even if its
                     * numeric entry was attempted first. Retry the unannotated
                     * formals with exact tagged values. An already emitted
                     * recursive caller has committed to the earlier signature. */
                    for (ta_call_site *site = start_body.calls; site; site = site->previous)
                        if (site->function == entry->index) return false;
                    for (uint32_t j = 0; j < function->parameter_count; ++j)
                        if (function->inferred_parameters & (1u << j)) function->parameter_types[j] = TA_DYNAMIC;
                    function->inferred_parameters = 0;
                } else return false;
                compilation->status = TA_TINYSCRIPT_OK;
                *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
                ta_copy(program->assumed_results, previous_assumptions, sizeof previous_assumptions);
                ta_restore_emission(&body, &start_body);
                reader.position = function->body;
                body = (ta_body){.function = function, .owner = entry->index, .program = program,
                    .private_disabled = private_disabled, .writer = {&program->code, false}};
            }
            uint8_t assumed = program->assumed_results[entry->index];
            if (assumed != 0 && assumed != function->result_type)
                return ta_error(&reader, "recursive returns require a consistent representation");
            ta_version_intrinsic_kernel(&reader, &body, start);
            function->code = (ta_bytes){program->code.data + start, program->code.length - start};
            ta_prepare_worker(compilation, program, entry->index);
            active[entry->index] = false;
            --depth;
        }
    }
    return true;
}

/* Evaluate dependencies in source import order. Visiting an active module
 * closes a cycle without executing its declarations twice. All expressions
 * share a single start frame, irrespective of how many modules are linked. */
static bool ta_compile_initializers(ta_compilation *compilation, ta_program *p)
{
    if (!p->start_function) return true;
    ta_function *fn = &p->functions[p->start_function - 1];
    ta_body body = {.function = fn, .owner = p->start_function - 1, .program = p, .writer = {&p->code, false}};
    size_t start = p->code.length;
    bool visited[TA_MAX_FUNCTIONS] = {false};
    uint32_t root = compilation->request->entry_source;
    struct ta_visit { uint32_t source; const ta_dependency *next; };
    struct ta_visit stack[TA_MAX_FUNCTIONS] = {{root, p->plans[root].dependency}};
    visited[root] = true;
    uint32_t depth = 1;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) {
                visited[target] = true;
                stack[depth++] = (struct ta_visit){target, p->plans[target].dependency};
            }
            continue;
        }
        for (const ta_module_step *step = p->plans[top->source].first; step; step = step->next) {
            ta_tokens span = p->sources[top->source];
            span.count = step->end;
            ta_reader r = {compilation, &span, top->source, step->begin};
            const ta_module_binding *b = step->binding;
            if (!b) {
                if (!ta_simple_statement(&r, &body) || r.position != span.count)
                    return ta_error(&r, "unsupported module statement");
                continue;
            }
            uint8_t type = b->end ? ta_compile_expression(&r, &body) : TA_VOID;
            if (!type || r.position != span.count) return ta_error(&r, "unsupported module initializer expression");
            if (b->type == TA_DYNAMIC) ta_box_value(&body, type);
            else if (b->type != type) return ta_error(&r, "module initializer type mismatch");
            ta_index_instruction(&body.writer, TA_OP_GLOBAL_SET, b->index);
            if (b->flag) {
                ta_integer(&body.writer, 1);
                ta_index_instruction(&body.writer, TA_OP_GLOBAL_SET, b->flag - 1);
            }
        }
        --depth;
    }
    ta_write_byte(&body.writer, TA_OP_END);
    fn->code = (ta_bytes){p->code.data + start, p->code.length - start};
    return !body.writer.failed;
}

/* Generic entries share a WASM signature. Arguments live in the WASM frame,
 * so selecting a callback at runtime requires no heap argument array. */
static ta_function *ta_generic_entry(ta_program *program, uint32_t parameters)
{
    if (program->function_count == TA_MAX_FUNCTIONS) return NULL;
    ta_function *fn = &program->functions[program->function_count++];
    fn->parameter_count = parameters;
    for (uint32_t i = 0; i + 1 < parameters; ++i) fn->parameter_types[i] = TA_DYNAMIC;
    fn->parameter_types[parameters - 1] = TA_BOOLEAN; /* WASM i32 argc */
    fn->result_type = TA_DYNAMIC;
    return fn;
}

/* Preserve observable source facts after compiling the generic frame, whose
 * WASM signature includes the receiver, callee and actual argument count. */
static bool ta_describe_callable(ta_reader *reader, ta_body *body, const ta_function *source, ta_function *entry)
{
    entry->callable_kind = source->callable_kind ? source->callable_kind : TA_JS_CONSTRUCTOR;
    entry->source_arity = (uint8_t)source->parameter_count;
    entry->text_start = source->text_start;
    entry->text_end = source->text_end;
    ta_token name = {.kind = TA_WORD, .text = source->name};
    if (!name.text.length && source->inferred_name && source->inferred_name != UINT32_MAX)
        name = body->program->sources[source->source].tokens[source->inferred_name - 1];
    return ta_intern_string(reader, body, name, &entry->name_offset, NULL);
}

static uint32_t ta_frame_local(ta_function *fn, uint8_t type)
{
    uint32_t slot = fn->parameter_count + fn->local_count;
    if (slot >= TA_MAX_LOCALS) return UINT32_MAX;
    fn->local_types[fn->local_count++] = type;
    return slot;
}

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
    ta_call_definition(body, TA_MAX_FUNCTIONS);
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

    ta_search_get(body, 0, exec_key);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_search_type(body, method, TA_NAME_FUNCTION);
    ta_empty_block(w, TA_OP_IF);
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

    ta_index_instruction(w, TA_OP_LOCAL_GET, 0);
    ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_DESCRIPTOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, descriptor);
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
    ta_reader reader = {compilation, p->sources, 0, 0};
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
    ta_call_intrinsic(body, TA_INTRINSIC_REGEXP_UNCOMPILED);
    ta_write_byte(w, TA_OP_DROP);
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
    if (program->table_count) {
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
static bool ta_build_descriptor_driver(ta_program *program)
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
static bool ta_build_own_value_driver(ta_program *program)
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
static void ta_dispatch_no_arguments(ta_body *body, uint32_t receiver, uint32_t method)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, method);
    for (unsigned i = 0; i < body->program->arity; ++i) ta_box_value(body, TA_VOID);
    ta_integer(&body->writer, 0);
    ta_call_definition(body, TA_MAX_FUNCTIONS);
}

static void ta_read_protocol_property(ta_body *body, uint32_t receiver, uint8_t kind, int32_t name)
{
    ta_index_instruction(&body->writer, TA_OP_LOCAL_GET, receiver);
    ta_write_byte(&body->writer, TA_OP_I64_CONST);
    ta_write_signed64(&body->writer, ta_tag_prefix(kind) | (uint32_t)name);
    ta_call_intrinsic(body, TA_INTRINSIC_PROPERTY_READ);
}

/* IteratorToList(source) fills a fresh caller-owned array. GetMethod,
 * IteratorNext and the two result property reads execute as ordinary guest
 * calls. The loop backedge is fuel-metered even for a native iterator. */
static bool ta_build_iterable_driver(ta_program *program)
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
    ta_read_protocol_property(&body, 2, TA_STRING, TA_FIELD_CAUSE);
    ta_call_intrinsic(&body, TA_INTRINSIC_PROPERTY_WRITE);
    ta_write_byte(w, TA_OP_DROP);
    ta_write_byte(w, TA_OP_END);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_write_byte(w, TA_OP_I32_EQZ);
    ta_empty_block(w, TA_OP_IF);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 1);
    ta_write_byte(w, TA_OP_RETURN);
    ta_write_byte(w, TA_OP_END);
    ta_read_protocol_property(&body, 0, TA_SYMBOL, TA_WELL_KNOWN_ITERATOR);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_dispatch_no_arguments(&body, 0, method);
    ta_call_intrinsic(&body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, iterator);
    ta_read_protocol_property(&body, iterator, TA_STRING, TA_FIELD_NEXT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, method);
    ta_empty_block(w, TA_OP_BLOCK);
    ta_empty_block(w, TA_OP_LOOP);
    ta_dispatch_no_arguments(&body, iterator, method);
    ta_call_intrinsic(&body, TA_INTRINSIC_REQUIRE_OBJECT);
    ta_index_instruction(w, TA_OP_LOCAL_SET, step);
    ta_read_protocol_property(&body, step, TA_STRING, TA_FIELD_DONE);
    ta_call_intrinsic(&body, TA_INTRINSIC_VALUE_TRUTH);
    ta_index_instruction(w, TA_OP_BR_IF, 1);
    ta_index_instruction(w, TA_OP_LOCAL_GET, 3);
    ta_read_protocol_property(&body, step, TA_STRING, TA_FIELD_VALUE);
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
    ta_call_definition(body, TA_MAX_FUNCTIONS);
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

static bool ta_build_coercion_driver(ta_compilation *compilation, ta_program *program)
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
    ta_reader reader = {compilation, program->sources, 0, 0};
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
            ta_integer(w, ta_intrinsics[id].coerce_hint);
            ta_call_definition(&body, driver);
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

static bool ta_build_dispatch(ta_compilation *compilation, ta_program *program)
{
    uint32_t definitions = program->function_count;
    bool needs_dispatch = program->needs_descriptors || program->intrinsic_slots[TA_INTRINSIC_CALL_UNARY] != 0;
    for (ta_call_site *site = program->calls; site; site = site->previous)
        if (site->function >= TA_MAX_FUNCTIONS) needs_dispatch = true;
    if (!needs_dispatch && !program->closure_count) {
        /* Identity comparisons, collection keys and proven direct calls need
         * a valid identity but never enter a generic body. */
        for (uint32_t i = 0; i < definitions; ++i) {
            if (!program->addressed[i]) continue;
            uint32_t slot = TA_FIRST_GUEST_SLOT + i;
            ta_function *fn = &program->functions[i];
            ta_reader reader = {compilation, &program->sources[fn->source], fn->source, fn->body};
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
            ta_lexical *lexical = i < definitions ? NULL : program->closures[i - definitions];
            const ta_function *source = lexical ? &lexical->source : &program->functions[i];
            ta_function *fn = ta_generic_entry(program, program->arity + 4u);
            if (!fn) return false;
            fn->source = source->source;
            fn->name = source->name;
            fn->end = source->end;
            program->table_functions[slot] = program->function_count;
            if (slot >= program->table_count) program->table_count = slot + 1;
            ta_body body = {.function = fn, .generic_source = source, .lexical = lexical, .owner = i, .program = program, .writer = {&program->code, false}};
            ta_reader reader = {compilation, &program->sources[source->source], source->source, source->body};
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
        if (site->function == UINT32_MAX) constructs = true;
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
    if (p->function_count == TA_MAX_FUNCTIONS) return false;
    ta_function *fn = &p->functions[p->function_count++];
    compilation->sources[source] = (ta_tinyscript_source){ta_text("Array.prototype.ts"), ta_text(code)};
    ta_tokens *tokens = &p->sources[source];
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

static bool ta_build_visitors(ta_compilation *compilation, ta_program *p,
                              ta_tinyscript_compiler *scanner, uint32_t source)
{
    if (p->dispatch && p->dynamic_visitors) {
        p->species_result = p->function_count;
        if (!ta_compile_visitor(compilation, p, scanner, source, ta_species_result, TA_DYNAMIC, 0)) return false;
    }
    struct { uint32_t key, index; } entries[TA_MAX_FUNCTIONS];
    uint32_t count = 0;
    for (ta_call_site *call = p->calls; call; call = call->previous) {
        if (call->function <= TA_MAX_FUNCTIONS || call->function == UINT32_MAX) continue;
        uint32_t key = call->function - TA_MAX_FUNCTIONS - 1u;
        uint32_t method = key % TA_ARRAY_VISITORS, reducer = key / TA_ARRAY_VISITORS;
        uint32_t entry = 0;
        while (entry < count && entries[entry].key != key) ++entry;
        if (entry < count) { call->function = entries[entry].index; continue; }
        call->function = p->function_count;
        entries[count].key = key;
        entries[count++].index = call->function;
        const char *code = reducer ? ta_array_visitors[method].numeric : ta_array_visitors[method].source;
        if (!ta_compile_visitor(compilation, p, scanner, source, code, ta_array_visitors[method].result, reducer)) return false;
    }
    if (p->dispatch && p->dynamic_visitors) {
        p->array_visitor = p->function_count + 1;
        if (!ta_compile_visitor(compilation, p, scanner, source, ta_dynamic_visitors, TA_DYNAMIC, 0)) return false;
    }
    return true;
}

static bool ta_valid_layout_name(ta_bytes name)
{
    return name.length && name.length <= UINT32_MAX && name.data && ta_valid_utf8(name);
}

static bool ta_valid_layouts(const ta_tinyscript_compile_request *request)
{
    if (request->layout_count && !request->layouts) return false;
    for (uint32_t i = 0; i < request->layout_count; ++i) {
        const ta_tinyscript_record_layout *layout = &request->layouts[i];
        if (layout->source >= request->source_count || !ta_valid_layout_name(layout->binding) ||
            (layout->function_name.length && !ta_valid_layout_name(layout->function_name)) ||
            !layout->fields || !layout->field_count || layout->field_count > INT32_MAX) return false;
        for (uint32_t j = 0; j < layout->field_count; ++j) {
            if (!ta_valid_layout_name(layout->fields[j])) return false;
            for (uint32_t k = 0; k < j; ++k)
                if (ta_equal(layout->fields[j], layout->fields[k])) return false;
        }
        for (uint32_t j = 0; j < i; ++j) {
            const ta_tinyscript_record_layout *other = &request->layouts[j];
            if (other->source == layout->source && ta_equal(other->binding, layout->binding) &&
                ta_equal(other->function_name, layout->function_name)) return false;
        }
    }
    return true;
}

static ta_tinyscript_status ta_compile_module(ta_tinyscript_compiler *compiler,
                                              const ta_tinyscript_compile_request *request,
                                              ta_tinyscript_compile_result *result)
{
    if (request == NULL || result == NULL || request->source_count == 0 ||
        request->source_count > TA_MAX_FUNCTIONS || request->entry_source >= request->source_count ||
        request->sources == NULL || request->workspace.data == NULL || result->image.data == NULL)
        return TA_TINYSCRIPT_INVALID;
    if (request->script_count > request->source_count || (request->script_count && !request->scripts) || !ta_valid_layouts(request))
        return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        if (unit.source >= request->source_count || !unit.export_name.data || !unit.export_name.length ||
            unit.export_name.length > UINT32_MAX || !ta_valid_utf8(unit.export_name) ||
            ta_equal(unit.export_name, ta_text("tinyscript.exception")) ||
            ta_equal(unit.export_name, ta_text("memory"))) return TA_TINYSCRIPT_INVALID;
    }
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        .request = request, .source_count = request->source_count, .diagnostic = &result->diagnostic,
        .arena = {request->workspace.data, request->workspace.capacity, 0},
    };
    uint32_t capacity_sources = request->resolve == NULL && request->source_count < TA_MAX_FUNCTIONS ? request->source_count + 1 : TA_MAX_FUNCTIONS;
    size_t source_bytes = (size_t)(capacity_sources + 1) * sizeof(ta_tinyscript_source);
    compilation.sources = ta_allocate(&compilation.arena, source_bytes, _Alignof(ta_tinyscript_source));
    if (compilation.sources == NULL) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t index = 0; index < request->source_count; ++index) {
        ta_tinyscript_source source = request->sources[index];
        if (source.name.length == 0 || source.name.data == NULL || source.name.length > UINT32_MAX ||
            (source.text.length != 0 && source.text.data == NULL) || source.text.length > UINT32_MAX)
            return TA_TINYSCRIPT_INVALID;
        compilation.sources[index] = source;
    }
    ta_program *program = ta_allocate(&compilation.arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    program->scratch = &compilation.arena;
    size_t sources_size = (size_t)(capacity_sources + 1) * sizeof(ta_tokens);
    size_t plan_bytes = (size_t)capacity_sources * sizeof *program->plans;
    program->plans = ta_allocate(&compilation.arena, plan_bytes, _Alignof(ta_module_plan));
    if (!program->plans) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program->plans, plan_bytes);
    program->sources = ta_allocate(&compilation.arena, sources_size, _Alignof(ta_tokens));
    if (program->sources == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program->sources, sources_size);
    if (!compiler) compiler = ta_scanner_open(&compilation.arena, (compilation.arena.capacity - compilation.arena.used) / 2);
    if (!compiler || !ta_inventory(&compilation, program, compiler))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    size_t available = compilation.arena.capacity - compilation.arena.used;
    size_t capacity = available / 4;
    if (capacity > result->image.capacity) capacity = result->image.capacity;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    program->code = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    program->data = (ta_buffer){ta_allocate(&compilation.arena, capacity, 1), capacity, 0};
    program->arity = compilation.supplied_arguments < TA_SOURCE_PARAMETERS ?
        compilation.supplied_arguments : TA_SOURCE_PARAMETERS;
    if (!program->arity) program->arity = 1;
    for (uint32_t i = 0; i < compilation.source_count; ++i) {
        const ta_tokens *source = &program->sources[i];
        for (uint32_t j = 0; j + 2 < source->count; ++j) {
            if (!program->arity && ta_is(source->tokens[j], "instanceof")) program->arity = 1;
            ta_token token = source->tokens[j];
            if (ta_is(token, "[") || ta_is(token, "Reflect") || ta_is(token, "Object")) program->dynamic_visitors = true;
            if (!ta_is(token, ".")) continue;
            ta_token field = source->tokens[j + 1];
            for (unsigned k = 0; k < TA_ARRAY_VISITORS; ++k)
                if (ta_is(field, ta_array_visitors[k].name)) program->dynamic_visitors = true;
            if (ta_is(field, "apply") || ta_is(field, "bind")) program->arity = TA_SOURCE_PARAMETERS;
            if (!ta_is(source->tokens[j + 2], "(")) continue;
            if (j && ta_is(source->tokens[j - 1], "Reflect") && (ta_is(field, "apply") || ta_is(field, "construct"))) {
                program->arity = TA_SOURCE_PARAMETERS;
                break;
            }
            for (unsigned k = 0; k < TA_ARRAY_VISITORS; ++k) {
                if (!ta_is(field, ta_array_visitors[k].name)) continue;
                unsigned supplied = ta_array_visitors[k].numeric ? 4u : 3u;
                if (program->arity < supplied) program->arity = supplied;
                break;
            }
        }
    }
    if (program->dynamic_visitors && program->arity < 4) program->arity = 4;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].parameter_count > program->arity) program->arity = program->functions[i].parameter_count;
    if (!program->data.data) return TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_regexes(&compilation, program)) return compilation.status ? compilation.status : TA_TINYSCRIPT_LIMIT;
    for (ta_module_binding *b = program->bindings; b; b = b->next) {
        if (program->evaluate_modules || b->literal.kind != TA_LITERAL_STRING) continue;
        ta_reader at = {&compilation, &program->sources[b->source], b->source, 0};
        ta_body literals = {.program = program};
        uint32_t offset;
        if (!ta_intern_string(&at, &literals, b->literal, &offset, NULL)) return compilation.status;
        b->bits |= offset;
    }
    if (!ta_inventory_closures(&compilation, program) || !ta_compile_program(&compilation, program) ||
        !ta_compile_initializers(&compilation, program) || !ta_build_dispatch(&compilation, program) ||
        (program->dispatch && (!ta_build_descriptor_driver(program) || !ta_build_own_value_driver(program) || !ta_build_iterable_driver(program))) || !ta_build_visitors(&compilation, program, compiler, capacity_sources) ||
        (program->dispatch && !ta_build_coercion_driver(&compilation, program)))
        return compilation.status != TA_TINYSCRIPT_OK ? compilation.status : TA_TINYSCRIPT_LIMIT;
    _Static_assert(TA_MAX_FUNCTIONS + TA_ALL_INTRINSICS + TA_LITERAL_FIELDS <= (1 << 14), "two-byte call index");
    for (ta_call_site *call = program->calls; call != NULL; call = call->previous) {
        uint32_t target = call->function;
        if (target == TA_MAX_FUNCTIONS && !program->table_count && !program->regex_objects) {
            /* With no guest call targets or protocol overrides the dispatcher
             * only forwards the same argument lanes into this import. */
            target = program->intrinsic_slots[TA_INTRINSIC_CALL_NATIVE_FRAME] - 1u;
        } else {
            if (target == TA_MAX_FUNCTIONS) target = program->dispatch;
            else if (target == UINT32_MAX) target = program->construct;
            target += program->intrinsic_count;
        }
        call->operand[0] = (uint8_t)((target & 127) | 128);
        call->operand[1] = (uint8_t)(target >> 7);
    }
    ta_image image = {
        .bindings = program->bindings, .binding_count = program->binding_count,
        .flag_count = program->flag_count, .start_function = program->start_function,
        .functions = program->functions, .count = program->function_count, .entry_source = request->entry_source,
        .data = {program->data.data, program->data.length}, .debug = request->debug != 0,
        .sources = compilation.sources, .source_count = compilation.source_count,
        .exception_tag = program->exception_tag, .input_memory = program->input_memory, .export_memory = program->export_memory || program->input_memory,
        .own_value_driver = program->own_value_driver ? program->own_value_driver + program->intrinsic_count : 0,
        .iterable_driver = program->iterable_driver ? program->iterable_driver + program->intrinsic_count : 0,
        .coercions = program->coercions,
        .definition_driver = program->definition_driver ? program->definition_driver + program->intrinsic_count : 0,
        .dispatch = program->dispatch ? program->dispatch + program->intrinsic_count + 1u : 0,
        .array_visitor = program->array_visitor,
        .table_functions = program->table_functions, .table_count = program->table_count, .call_arity = program->arity + 3,
        .imports = program->intrinsics, .import_count = program->intrinsic_count, .layouts = program->layouts,
    };
    if (image.input_memory && image.data.length > TA_INPUT_ADDRESS) return TA_TINYSCRIPT_LIMIT;
    if (!ta_emit(&image, &result->image, &compilation.arena)) {
        result->image.length = 0;
        return TA_TINYSCRIPT_LIMIT;
    }
    return TA_TINYSCRIPT_OK;
}


ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result)
{
    return ta_compile_module(NULL, request, result);
}

ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result)
{
    if (compiler == NULL) return TA_TINYSCRIPT_INVALID;
    return ta_compile_module(compiler, request, result);
}
