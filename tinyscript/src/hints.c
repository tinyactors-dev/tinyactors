/* Type and layout hints: TypeScript annotations, host record layouts, slot hints from shapes,
 * function signatures. */
#include "compiler-internal.h"

/* These utilities preserve property names. Optionality and readonly only
 * change static typing, so all three retain the same checked prediction. */
const ta_tinyscript_record_layout *ta_host_layout(const ta_reader *reader, ta_bytes function_name, ta_bytes binding)
{
    const ta_tinyscript_compile_request *request = reader->compilation->request;
    for (uint32_t i = 0; i < request->layout_count; ++i) {
        const ta_tinyscript_record_layout *layout = &request->layouts[i];
        if (layout->source == reader->source_index && ta_equal(layout->binding, binding) &&
            ta_equal(layout->function_name, function_name)) return layout;
    }
    return NULL;
}

int32_t ta_host_slot(const ta_tinyscript_record_layout *layout, ta_bytes field)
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
const ta_token *ta_nested_shape(const ta_reader *reader, const ta_token *field)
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
int32_t ta_shape_slot(const ta_tokens *source, const ta_token *shape, ta_token field, const ta_token **member)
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

static uint8_t ta_read_annotation(ta_reader *reader, bool *arguments);

/* A type the hints read gives its representation; any other annotation
 * the grammar delimits (a type predicate, readonly T[], a literal type, a
 * function type, an imported or generic name, ...) is erased: dynamic. */
uint8_t ta_annotation(ta_reader *reader, uint8_t fallback, bool *arguments)
{
    ta_token colon = ta_peek(reader);
    if (!ta_take(reader, ":")) return fallback;
    if (colon.type_fact != TA_TS_ANNOTATION) return ta_read_annotation(reader, arguments);
    uint32_t end = ta_token_at_byte(reader, colon.type_end);
    ta_compilation *compilation = reader->compilation;
    if (compilation->status != TA_TINYSCRIPT_OK) return 0;
    uint8_t type = ta_read_annotation(reader, arguments);
    if (type && compilation->status == TA_TINYSCRIPT_OK && reader->position == end) return type;
    compilation->status = TA_TINYSCRIPT_OK;
    *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
    if (arguments) *arguments = false;
    reader->position = end;
    return TA_DYNAMIC;
}

static uint8_t ta_read_annotation(ta_reader *reader, bool *arguments)
{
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

const ta_token *ta_declared_shape(const ta_reader *reader, uint32_t colon, uint8_t type)
{
    if (type != TA_DYNAMIC || reader->position <= colon + 1) return NULL;
    const ta_token *token = &reader->source->tokens[colon + 1];
    uint32_t end = ta_after_record_type(reader->source, token)[-1].source_end;
    if (reader->source->tokens[reader->position - 1].source_end != end) return NULL;
    return ta_annotation_shape(reader, token);
}

uint8_t ta_parameter_type(ta_reader *reader, ta_function *function, unsigned index,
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

bool ta_line_break(const ta_reader *reader)
{
    if (reader->position == 0 || reader->position >= reader->source->count) return false;
    ta_token previous = reader->source->tokens[reader->position - 1];
    size_t start = previous.source_end;
    size_t end = ta_peek(reader).offset;
    ta_bytes bytes = reader->compilation->sources[reader->source_index].text;
    return ta_has_line_break(bytes, start, end);
}

bool ta_same_line_after(const ta_reader *reader)
{
    ta_reader after = *reader;
    ++after.position;
    return !ta_line_break(&after);
}

bool ta_end_statement(ta_reader *reader)
{
    return ta_take(reader, ";") || ta_is(ta_peek(reader), "}") ||
        ta_peek(reader).text.length == 0 || ta_line_break(reader) ||
        ta_error(reader, "expected a semicolon or line break");
}

bool ta_signature(ta_reader *reader, ta_function *function)
{
    if (!ta_identifier(reader, &function->name)) return false;
    ta_skip_type_span(reader, TA_TS_PARAMETERS);
    if (!ta_expect(reader, "(")) return false;
    bool plain_arguments = false;
    while (!ta_take(reader, ")")) {
        uint32_t index = function->parameter_count;
        if (index >= TA_SOURCE_PARAMETERS) return ta_error(reader, "too many parameters");
        if (!ta_parameter_target(reader, function, index)) return false;
        for (uint32_t previous = 0; previous < index && function->parameters[index].length; ++previous)
            if (ta_equal(function->parameters[previous], function->parameters[index]))
                return ta_early_error(reader, "duplicate parameter");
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
        if (!ta_parameter_initializer(reader, function, index)) return false;
        if (function->rest_parameter == index + 1 || (function->parameter_forms &&
            (function->parameter_forms[index].pattern || function->parameter_forms[index].initializer))) {
            /* Such a parameter reads undefined, an array or any value: it is dynamic. */
            type = TA_DYNAMIC;
            function->inferred_parameters &= ~(1u << index);
        }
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
                function->result_type = function->generator ? TA_DYNAMIC : TA_NUMBER; /* A generator's completes any value. */
        } else {
            ++reader->position;
        }
    }
    return ta_error(reader, "unterminated function body");
}
