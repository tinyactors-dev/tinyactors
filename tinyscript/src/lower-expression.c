/* Lowering of expressions: operands, global and binding access, updates, conditionals, templates,
 * construction and optional chains. */
#include "compiler-internal.h"

bool ta_throw_error(ta_emitter at, uint32_t kind, ta_bytes message)
{
    ta_reader *reader = at.reader;
    ta_body *body = at.body;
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

/* Tagged templates (ECMA-262, 13.3.11). Each site's template object lives in a hidden module
 * binding that inventory allocates, so that one site gives one object (13.2.8.4) however often
 * its function is lowered. A site is a template that follows a token an operand can end with;
 * lowering decides which of them are calls. */
static const ta_bytes ta_site_name = {(const uint8_t *)"#template", 9};

static bool ta_site_follows(ta_token previous)
{
    static const char *const operators[] = {"return", "typeof", "void", "delete", "throw", "case", "yield", "await",
                                            "in", "of", "instanceof", "new", "else", "do", "extends"};
    if (previous.kind == TA_WORD) {
        for (size_t i = 0; i < sizeof operators / sizeof operators[0]; ++i)
            if (!previous.identifier && ta_is(previous, operators[i])) return false;
        return true;
    }
    return previous.kind == TA_LITERAL_NUMBER || previous.kind == TA_LITERAL_STRING || previous.kind == TA_LITERAL_REGEX ||
           previous.kind == TA_TEMPLATE_END || ta_is(previous, ")") || ta_is(previous, "]") || ta_is(previous, "}");
}

/* The token that ends the substitution opened at position. */
static uint32_t ta_substitution_end(const ta_tokens *source, uint32_t position)
{
    unsigned depth = 0;
    for (; position < source->count; ++position) {
        uint32_t kind = source->tokens[position].kind;
        if (kind == TA_SUBSTITUTION_BEGIN) ++depth;
        else if (kind == TA_SUBSTITUTION_END && --depth == 0) return position;
    }
    return position;
}

/* The next delimiter of the template whose text resumes after position. */
static uint32_t ta_template_delimiter(const ta_tokens *source, uint32_t position)
{
    while (position < source->count && source->tokens[position].kind == TA_TEMPLATE_CHUNK) ++position;
    return position;
}

bool ta_template_sites(ta_compilation *compilation, ta_program *program)
{
    for (uint32_t index = 0; index < compilation->source_count; ++index) {
        const ta_tokens *source = program->sources[index];
        for (uint32_t site = 1; site < source->count; ++site) {
            if (source->tokens[site].kind != TA_TEMPLATE_BEGIN || !ta_site_follows(source->tokens[site - 1])) continue;
            uint32_t arguments = 1;
            for (uint32_t at = ta_template_delimiter(source, site + 1);
                 at < source->count && source->tokens[at].kind == TA_SUBSTITUTION_BEGIN;
                 at = ta_template_delimiter(source, ta_substitution_end(source, at) + 1))
                ++arguments;
            /* Object.defineProperty takes three while the template object is built. */
            if (arguments < 3) arguments = 3;
            if (compilation->supplied_arguments < arguments) compilation->supplied_arguments = arguments;
            ta_module_binding *binding = ta_allocate(program->scratch, sizeof *binding, _Alignof(ta_module_binding));
            if (!binding) {
                ta_reader at = {compilation, source, index, site};
                return ta_error(&at, "template sites exceed workspace");
            }
            *binding = (ta_module_binding){.name = ta_site_name, .source = index, .index = program->binding_count++,
                .begin = site, .end = site, .type = TA_DYNAMIC, .bits = ta_tag_prefix(TA_VOID), .writable = true, .hoisted = true};
            if (program->last_binding) program->last_binding->next = binding;
            else program->bindings = binding;
            program->last_binding = binding;
        }
    }
    return true;
}

