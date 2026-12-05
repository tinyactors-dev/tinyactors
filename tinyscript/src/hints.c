/* Type and layout hints: TypeScript annotations, host record layouts, slot hints from shapes,
 * function signatures. */
#include "compiler-internal.h"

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

uint8_t ta_parameter_type(ta_reader *reader, const ta_parameter_annotation *parameter)
{
    ta_function *function = parameter->function;
    unsigned index = parameter->index;
    uint8_t fallback = parameter->fallback;
    bool *arguments = parameter->arguments;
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
        /* TypeScript's optional parameter (b?: T): a parameter whose argument may be missing, so
         * undefined is among its values; the ? and the annotation erase. */
        bool optional = ta_take(reader, "?");
        bool arguments = false;
        if (index == 0 && !ta_is(ta_peek(reader), ":") &&
            ta_equal(function->parameters[index], ta_text("args"))) plain_arguments = true;
        if (!ta_is(ta_peek(reader), ":")) function->inferred_parameters |= 1u << index;
        uint8_t type = ta_parameter_type(reader, &(ta_parameter_annotation){function, index, TA_NUMBER,
            index == 0 && ta_equal(function->name, ta_text("main")) ? &arguments : NULL});
        if (reader->compilation->status != TA_TINYSCRIPT_OK) return false;
        if (arguments) {
            if (index != 0 || !ta_equal(function->name, ta_text("main")) || !ta_expect(reader, ")"))
                return ta_error(reader, "only main takes a single string[] parameter");
            function->arguments_main = true;
            break;
        }
        if (type == TA_VOID) return ta_error(reader, "void is not a parameter type");
        if (!ta_parameter_initializer(reader, function, index)) return false;
        if (optional || function->rest_parameter == index + 1 || (function->parameter_forms &&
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
