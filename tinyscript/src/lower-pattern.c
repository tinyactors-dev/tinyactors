/* Lowering of binding patterns (ECMA-262 8.6.2, 14.3.3): object patterns
 * read properties, array patterns drive the iterator protocol in guest
 * code. The walk keeps its nesting on an explicit stack. */
#include "compiler-internal.h"

enum { TA_PATTERN_DEPTH = 32 };

typedef struct {
    uint32_t source; /* Local holding the value the pattern destructures. */
    uint32_t iterator, next, done, step; /* An array pattern's iterator record; done is i32. */
    uint32_t first_key, key_count; /* An object pattern's keys, kept for its rest. */
    uint32_t resume; /* Token after the pattern's default; zero when it has none. */
    bool array, rest, started, ended; /* ended: a rest element was the last one. */
} ta_pattern_frame;

/* The reference an assignment pattern's element writes: a name, or a
 * member whose base and key were evaluated before the value was read. */
typedef struct {
    uint32_t name; /* The name's token, inside any parentheses. */
    uint32_t object, key;
    bool member;
} ta_pattern_target;

typedef struct {
    ta_pattern_frame frames[TA_PATTERN_DEPTH];
    uint32_t keys[TA_MAX_LOCALS];
    uint32_t depth, key_count;
    ta_pattern_target target;
} ta_pattern_walk;

/* The index of the bracket that closes the one at open. */
uint32_t ta_pattern_close(const ta_tokens *source, uint32_t open)
{
    uint32_t depth = 0;
    for (uint32_t i = open; i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if ((ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) && --depth == 0) return i;
    }
    return source->count;
}

bool ta_pattern_head(ta_token token)
{
    return ta_is(token, "[") || ta_is(token, "{");
}

void ta_dynamic_constant(ta_writer *writer, uint8_t kind)
{
    ta_write_byte(writer, TA_OP_I64_CONST);
    ta_write_signed64(writer, ta_tag_prefix(kind));
}

static ta_parameter_form *ta_parameter_forms(ta_reader *reader, ta_function *function)
{
    if (!function->parameter_forms) {
        size_t bytes = TA_SOURCE_PARAMETERS * sizeof *function->parameter_forms;
        function->parameter_forms = ta_allocate(&reader->compilation->arena, bytes, _Alignof(ta_parameter_form));
        if (!function->parameter_forms) {
            ta_error(reader, "parameter forms exceed workspace");
            return NULL;
        }
        ta_zero(function->parameter_forms, bytes);
    }
    return function->parameter_forms;
}

/* One formal parameter's target: a name, a pattern, or a rest element of either. */
bool ta_parameter_target(ta_reader *reader, ta_function *function, uint32_t index)
{
    if (index == 0) function->parameter_head = reader->position;
    if (function->rest_parameter) return ta_early_error(reader, "a rest parameter must be last");
    if (ta_take(reader, "...")) function->rest_parameter = (uint8_t)(index + 1);
    if (!ta_pattern_head(ta_peek(reader))) return ta_identifier(reader, &function->parameters[index]);
    ta_parameter_form *forms = ta_parameter_forms(reader, function);
    if (!forms) return false;
    forms[index].pattern = reader->position + 1;
    function->parameters[index] = (ta_bytes){0};
    reader->position = ta_pattern_close(reader->source, reader->position) + 1;
    return reader->position <= reader->source->count || ta_error(reader, "unterminated pattern");
}

/* A formal parameter's initializer, after its annotation: recorded and skipped. */
bool ta_parameter_initializer(ta_reader *reader, ta_function *function, uint32_t index)
{
    if (function->rest_parameter == index + 1) {
        if (ta_is(ta_peek(reader), "=")) return ta_early_error(reader, "a rest parameter has no initializer");
        return ta_is(ta_peek(reader), ")") || ta_early_error(reader, "a rest parameter must be last");
    }
    if (!ta_take(reader, "=")) return true;
    ta_parameter_form *forms = ta_parameter_forms(reader, function);
    if (!forms) return false;
    forms[index].initializer = reader->position + 1;
    for (uint32_t depth = 0; reader->position < reader->source->count; ++reader->position) {
        ta_token token = ta_peek(reader);
        if (!depth && (ta_is(token, ",") || ta_is(token, ")"))) return true;
        if (ta_is(token, "(") || ta_is(token, "[") || ta_is(token, "{")) ++depth;
        else if (ta_is(token, ")") || ta_is(token, "]") || ta_is(token, "}")) --depth;
    }
    return ta_error(reader, "unterminated parameter initializer");
}

/* Whether every parameter is a plain name, so a call may pass them directly. */
bool ta_plain_parameters(const ta_function *function)
{
    return !function->parameter_forms && !function->rest_parameter && !function->names_arguments;
}

/* Whether the code of a non-arrow function names arguments: its parameter list and body,
 * its arrows included, other functions not. */
static bool ta_names_arguments(const ta_program *program, const ta_function *function)
{
    const ta_tokens *source = program->sources[function->source];
    uint32_t first = function->parameter_forms ? function->parameter_head : function->body;
    for (uint32_t i = first; i < function->end && i < source->count; ++i) {
        ta_token token = source->tokens[i];
        if (token.closure && !program->closures[token.closure - 1]->arrow) {
            i = program->closures[token.closure - 1]->after - 1;
            continue;
        }
        if (token.identifier && ta_is(token, "arguments") && (i == first || !ta_is(source->tokens[i - 1], ".")))
            return true;
    }
    return false;
}

/* Marks the functions that make an arguments object, once the closures are known. */
bool ta_mark_arguments(ta_program *program)
{
    for (uint32_t i = 0; i < program->definitions; ++i) {
        ta_function *function = &program->functions[i];
        if (i + 1 != program->start_function && i + 1 != program->module_body && !function->script)
            function->names_arguments = ta_names_arguments(program, function);
    }
    for (uint32_t i = 0; i < program->closure_count; ++i) {
        ta_lexical *closure = program->closures[i];
        if (!closure->arrow && !closure->initializer && !closure->static_block)
            closure->source.names_arguments = ta_names_arguments(program, &closure->source);
    }
    return true;
}

/* The function's length: the parameters before the first initializer or rest. */
uint32_t ta_parameter_length(const ta_function *function)
{
    for (uint32_t i = 0; i < function->parameter_count; ++i)
        if (function->rest_parameter == i + 1 || (function->parameter_forms && function->parameter_forms[i].initializer)) return i;
    return function->parameter_count;
}


/* Whether the pattern opening at open binds name: a name in an array
 * pattern, a shorthand property, a property's value or a rest element;
 * not a property key, an initializer or a computed key. */
bool ta_pattern_binds(const ta_tokens *source, uint32_t open, ta_bytes name)
{
    bool object[TA_PATTERN_DEPTH];
    uint32_t depth = 0, close = ta_pattern_close(source, open);
    for (uint32_t i = open; i <= close && i < source->count; ++i) {
        ta_token token = source->tokens[i];
        bool after_colon = i > open && (ta_is(source->tokens[i - 1], ":") || ta_is(source->tokens[i - 1], "..."));
        if (ta_pattern_head(token)) {
            if (depth && object[depth - 1] && !after_colon) { i = ta_pattern_close(source, i); continue; } /* [key] */
            if (depth == TA_PATTERN_DEPTH) return false;
            object[depth++] = ta_is(token, "{");
        } else if (ta_is(token, "]") || ta_is(token, "}")) {
            if (depth) --depth;
        } else if (ta_is(token, "=")) {
            for (uint32_t nested = 0; i + 1 < source->count; ++i) {
                ta_token next = source->tokens[i + 1];
                if (!nested && (ta_is(next, ",") || ta_is(next, "]") || ta_is(next, "}"))) break;
                if (ta_is(next, "(") || ta_is(next, "[") || ta_is(next, "{")) ++nested;
                else if (ta_is(next, ")") || ta_is(next, "]") || ta_is(next, "}")) --nested;
            }
        } else if (token.kind == TA_WORD && depth && ta_equal(token.text, name)) {
            bool key = object[depth - 1] && !after_colon && i + 1 < source->count && ta_is(source->tokens[i + 1], ":");
            if (!key) return true;
        }
    }
    return false;
}

