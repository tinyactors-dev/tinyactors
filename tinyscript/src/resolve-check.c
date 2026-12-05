/* The resolve pass's differential check (mise run resolve-check): built only with TA_RESOLVE_CHECK,
 * it runs the pass on each source the scanner has just turned into tokens and compares the pass's
 * facts with the scanner's, reporting each difference through ta_resolve_report, which the check's
 * drivers link (tests/resolve-report.c). A difference is a finding, not a failure: the task
 * classifies it (docs/compiler.md, "Resolving names"). The tables are released when the check
 * returns, so the compilation goes on as an ordinary one does. */
#include "resolve.h"

#ifdef TA_RESOLVE_CHECK

typedef struct {
    const ta_resolved_source *resolved;
    const ta_tokens *tokens;
    const ta_tinyscript_source *source;
} ta_check;

/* A difference at a byte: its category, and the scanner's value and the pass's (ta_pair). */
typedef struct { const char *category; uint32_t at; uint64_t values; } ta_finding;

static void ta_differ(const ta_check *check, ta_finding finding)
{
    ta_resolve_report(&(ta_resolve_difference){.category = finding.category, .source = check->source, .at = finding.at,
        .scanner = (uint32_t)(finding.values >> 32), .pass = (uint32_t)finding.values});
}

static uint64_t ta_pair(uint32_t scanner, uint32_t pass)
{
    return (uint64_t)scanner << 32 | pass;
}

/* The first token at or after a byte. */
static uint32_t ta_first_token(const ta_check *check, uint32_t at)
{
    uint32_t low = 0, high = check->tokens->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (check->tokens->tokens[middle].offset < at) low = middle + 1;
        else high = middle;
    }
    return low;
}

/* The token that starts at a byte, or NULL. */
static const ta_token *ta_token_at(const ta_check *check, uint32_t at)
{
    uint32_t index = ta_first_token(check, at);
    return index < check->tokens->count && check->tokens->tokens[index].offset == at ? &check->tokens->tokens[index] : NULL;
}

static uint32_t ta_token_index(const ta_check *check, const ta_token *token)
{
    return (uint32_t)(token - check->tokens->tokens);
}

static bool ta_after_dot(const ta_check *check, const ta_token *token)
{
    uint32_t index = ta_token_index(check, token);
    return index > 0 && ta_equal(check->tokens->tokens[index - 1].text, ta_text("."));
}

static bool ta_before_call(const ta_check *check, const ta_token *token)
{
    uint32_t index = ta_token_index(check, token);
    return index + 1 < check->tokens->count && ta_equal(check->tokens->tokens[index + 1].text, ta_text("("));
}

/* A scanner's one-based token index of a name, as a byte: 0 none, UINT32_MAX a key computed at run time. */
static uint32_t ta_scanner_name(const ta_check *check, uint32_t inferred)
{
    if (inferred == 0 || inferred == UINT32_MAX || inferred > check->tokens->count) return inferred;
    return check->tokens->tokens[inferred - 1].offset;
}

static uint32_t ta_pass_name(bool found, bool computed, uint32_t start)
{
    return !found ? 0 : computed ? UINT32_MAX : start;
}

/* Lexical kinds: each binding's token, and each token the scanner marks. */
static void ta_check_bindings(const ta_check *check)
{
    const ta_resolved_source *resolved = check->resolved;
    for (uint32_t b = 0; b < resolved->binding_count; ++b) {
        const ta_resolved_binding *binding = &resolved->bindings[b];
        const ta_token *token = ta_token_at(check, binding->start);
        if (!token) { ta_differ(check, (ta_finding){"binding-without-token", binding->start, 0}); continue; }
        uint32_t lexical = binding->kind == TA_BIND_LET ? TA_LEXICAL_LET : binding->kind == TA_BIND_CONST ? TA_LEXICAL_CONST :
            binding->kind == TA_BIND_CLASS ? TA_LEXICAL_LET : TA_LEXICAL_NONE;
        if (token->lexical != lexical)
            ta_differ(check, (ta_finding){binding->for_head ? "lexical-for-head" : binding->kind == TA_BIND_CLASS ? "lexical-class" : "lexical",
                      binding->start, ta_pair(token->lexical, lexical)});
        bool var = binding->kind == TA_BIND_VAR;
        if (token->function_var != var) ta_differ(check, (ta_finding){"var", binding->start, ta_pair(token->function_var, var)});
    }
    for (uint32_t t = 0; t < check->tokens->count; ++t) {
        const ta_token *token = &check->tokens->tokens[t];
        if ((!token->lexical && !token->function_var) || token->kind != TA_WORD) continue;
        uint32_t found = ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings}, token->offset);
        if (found == TA_RESOLVE_NONE)
            ta_differ(check, (ta_finding){token->lexical ? "lexical-without-binding" : "var-without-binding", token->offset,
                      ta_pair(token->lexical ? token->lexical : 1, 0)});
    }
}

static uint8_t ta_scanner_form(const ta_token *token)
{
    return token ? token->form : TA_FORM_NONE;
}

/* The token the scanner puts a function's facts on: a method's on its parameters, the others' on the node's first. */
static const ta_token *ta_function_token(const ta_check *check, const ta_resolved_function *function)
{
    if (function->form != TA_FORM_METHOD) return ta_token_at(check, function->start);
    /* A method's type parameters come first when it has them: the scanner marks their "<". */
    for (uint32_t t = ta_first_token(check, function->start); t < check->tokens->count; ++t) {
        const ta_token *token = &check->tokens->tokens[t];
        if (token->offset > function->parameters) break;
        if (token->form == TA_FORM_METHOD && token->function_start == function->start) return token;
    }
    return ta_token_at(check, function->parameters);
}

static void ta_check_functions(const ta_check *check)
{
    const ta_resolved_source *resolved = check->resolved;
    for (uint32_t f = 0; f < resolved->function_count; ++f) {
        const ta_resolved_function *function = &resolved->functions[f];
        if (function->form == TA_FORM_NONE) continue;
        const ta_token *token = ta_function_token(check, function);
        if (ta_scanner_form(token) != function->form) {
            ta_differ(check, (ta_finding){"function-form", function->start, ta_pair(ta_scanner_form(token), function->form)});
            continue;
        }
        if (token->function_start != function->start || token->function_end != function->end)
            ta_differ(check, (ta_finding){"function-span", function->start, ta_pair(token->function_end, function->end)});
        uint32_t scanner = ta_scanner_name(check, token->inferred_name);
        uint32_t pass = ta_pass_name(function->has_inferred_name, function->computed_name, function->inferred_name);
        if (scanner != pass) ta_differ(check, (ta_finding){"function-inferred-name", function->start, ta_pair(scanner, pass)});
    }
    /* Every token the scanner gives a form has its function in the pass. */
    for (uint32_t t = 0; t < check->tokens->count; ++t) {
        const ta_token *token = &check->tokens->tokens[t];
        if (token->form == TA_FORM_NONE) continue;
        bool found = false;
        for (uint32_t f = 0; f < resolved->function_count && !found; ++f)
            found = resolved->functions[f].form != TA_FORM_NONE && ta_function_token(check, &resolved->functions[f]) == token;
        if (!found) ta_differ(check, (ta_finding){"function-without-pass", token->offset, ta_pair(token->form, 0)});
    }
}

static void ta_check_classes(const ta_check *check)
{
    const ta_resolved_source *resolved = check->resolved;
    for (uint32_t c = 0; c < resolved->class_count; ++c) {
        const ta_resolved_class *class = &resolved->classes[c];
        const ta_token *token = ta_token_at(check, class->start);
        if (!token || token->class_end != class->end) {
            ta_differ(check, (ta_finding){"class-span", class->start, ta_pair(token ? token->class_end : 0, class->end)});
            continue;
        }
        if (token->class_body != class->body) ta_differ(check, (ta_finding){"class-body", class->start, ta_pair(token->class_body, class->body)});
        if (token->class_declaration != class->declaration)
            ta_differ(check, (ta_finding){"class-declaration", class->start, ta_pair(token->class_declaration, class->declaration)});
        uint32_t scanner = ta_scanner_name(check, token->inferred_name);
        uint32_t pass = ta_pass_name(class->has_inferred_name, class->computed_name, class->inferred_name);
        if (scanner != pass) ta_differ(check, (ta_finding){"class-inferred-name", class->start, ta_pair(scanner, pass)});
    }
    for (uint32_t e = 0; e < resolved->element_count; ++e) {
        const ta_resolved_element *element = &resolved->elements[e];
        const ta_token *token = ta_token_at(check, element->start);
        if (!token || token->class_element_end != element->end) {
            ta_differ(check, (ta_finding){"element-span", element->start, ta_pair(token ? token->class_element_end : 0, element->end)});
            continue;
        }
        if (token->class_element_kind != element->kind)
            ta_differ(check, (ta_finding){"element-kind", element->start, ta_pair(token->class_element_kind, element->kind)});
        else if (element->kind && (token->field_value != element->value || (element->kind != TA_FIELD_BLOCK && token->field_property != element->property)))
            ta_differ(check, (ta_finding){"element-field", element->start, ta_pair(token->field_value, element->value)});
    }
}

/* The innermost pass function whose span holds a byte, or TA_RESOLVE_NONE for the top level. */
static uint32_t ta_function_holding(const ta_resolved_source *resolved, uint32_t at)
{
    uint32_t holder = TA_RESOLVE_NONE;
    for (uint32_t f = 0; f < resolved->function_count && resolved->functions[f].start <= at; ++f)
        if (at < resolved->functions[f].end) holder = f;
    return holder;
}

/* A module function or an import: what the token compiler's callee scan (ta_callable) can name. */
static bool ta_callable_binding(const ta_resolved_source *resolved, uint32_t binding)
{
    if (binding == TA_RESOLVE_NONE) return false;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    return resolved->scopes[entry->scope].kind == TA_SCOPE_MODULE &&
           (entry->kind == TA_BIND_FUNCTION || entry->kind == TA_BIND_IMPORT);
}

static uint32_t ta_module_name(const ta_resolved_source *resolved, ta_bytes name)
{
    for (uint32_t b = resolved->scope_count ? resolved->scopes[0].first_binding : TA_RESOLVE_NONE; b != TA_RESOLVE_NONE;
         b = resolved->bindings[b].next)
        if (ta_resolve_same_name(resolved->bindings[b].name, name)) return b;
    return TA_RESOLVE_NONE;
}

static uint32_t ta_reference_at(const ta_resolved_source *resolved, uint32_t at)
{
    return ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count, sizeof *resolved->references}, at);
}

/* Callees: the token scan's (a word before "(" and not after ".", naming a module function) against the
 * pass's calls of a module function, site by site; a site's caller is the innermost function. */
static void ta_check_calls(const ta_check *check)
{
    const ta_resolved_source *resolved = check->resolved;
    for (uint32_t t = 0; t < check->tokens->count; ++t) {
        const ta_token *token = &check->tokens->tokens[t];
        if (token->kind != TA_WORD || !ta_before_call(check, token) || ta_after_dot(check, token)) continue;
        if (!ta_callable_binding(resolved, ta_module_name(resolved, token->text))) continue;
        /* A declaration's own name precedes the body the token scan starts at. */
        if (ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings}, token->offset) != TA_RESOLVE_NONE)
            continue;
        bool found = false;
        for (uint32_t c = 0; c < resolved->call_count && !found; ++c) found = resolved->calls[c].start == token->offset;
        if (found) continue;
        uint32_t reference = ta_reference_at(resolved, token->offset);
        const char *category = reference == TA_RESOLVE_NONE ? "call-not-a-reference" :
            !ta_callable_binding(resolved, resolved->references[reference].binding) ? "call-shadowed" : "call-without-pass";
        ta_differ(check, (ta_finding){category, token->offset, ta_pair(1, 0)});
    }
    for (uint32_t c = 0; c < resolved->call_count; ++c) {
        const ta_resolved_call *call = &resolved->calls[c];
        if (!ta_callable_binding(resolved, resolved->references[call->reference].binding)) continue;
        const ta_token *token = ta_token_at(check, call->start);
        if (token && ta_before_call(check, token) && !ta_after_dot(check, token)) continue;
        if (call->construct && !(token && ta_before_call(check, token))) continue; /* new f: no call to scan. */
        const char *category = call->tagged ? "call-tagged" : call->optional ? "call-optional" :
            token && ta_after_dot(check, token) ? "call-after-dot" : "call-parenthesized";
        ta_differ(check, (ta_finding){category, call->start, ta_pair(0, 1)});
    }
}

/* Captures: the token rule of the old compiler (binding.c, ta_captured: a binding of a function is
 * captured when a nested function's tokens name it, not after ".", unless that nested function
 * declares the name as its own parameter, name or top-level var) against the pass's references. */
static bool ta_own_name(const ta_resolved_source *resolved, uint32_t function, ta_bytes name)
{
    uint32_t scope = resolved->functions[function].scope;
    for (uint32_t b = resolved->scopes[scope].first_binding; b != TA_RESOLVE_NONE; b = resolved->bindings[b].next) {
        const ta_resolved_binding *binding = &resolved->bindings[b];
        if ((binding->kind == TA_BIND_PARAMETER || binding->kind == TA_BIND_SELF || binding->kind == TA_BIND_VAR) &&
            ta_resolve_same_name(binding->name, name)) return true;
    }
    return false;
}

static void ta_check_captures(const ta_check *check)
{
    const ta_resolved_source *resolved = check->resolved;
    for (uint32_t b = 0; b < resolved->binding_count; ++b) {
        const ta_resolved_binding *binding = &resolved->bindings[b];
        uint32_t owner = resolved->scopes[binding->scope].function;
        if (owner == TA_RESOLVE_NONE) continue; /* Module bindings are globals: nothing captures them. */
        const ta_resolved_function *function = &resolved->functions[owner];
        bool scanner = false, shadowed = false, keyed = false;
        for (uint32_t t = ta_first_token(check, function->start); t < check->tokens->count; ++t) {
            const ta_token *token = &check->tokens->tokens[t];
            if (token->offset >= function->end) break;
            if (token->kind != TA_WORD || ta_after_dot(check, token) || !ta_resolve_same_name(token->text, binding->name) ||
                token->offset == binding->start) continue; /* A function declaration's name lies in its own span. */
            uint32_t inner = ta_function_holding(resolved, token->offset);
            if (inner == owner || inner == TA_RESOLVE_NONE) continue;
            uint32_t child = inner;
            while (resolved->functions[child].parent != owner) child = resolved->functions[child].parent;
            if (ta_own_name(resolved, child, binding->name)) continue;
            scanner = true;
            uint32_t reference = ta_reference_at(resolved, token->offset);
            if (reference == TA_RESOLVE_NONE) keyed = true;
            else if (resolved->references[reference].binding != b) shadowed = true;
        }
        if (scanner == binding->captured) continue;
        const char *category = !scanner ? "capture-without-scanner" : shadowed ? "capture-shadowed" :
            keyed ? "capture-not-a-reference" : "capture-without-pass";
        ta_differ(check, (ta_finding){category, binding->start, ta_pair(scanner, binding->captured)});
    }
}

bool ta_resolve_check(const ta_resolve_request *request, const ta_tokens *tokens)
{
    ta_compilation *compilation = request->compilation;
    size_t mark = compilation->arena.used;
    ta_resolved_source resolved;
    bool good = ta_resolve(request, &resolved);
    if (good) {
        ta_check check = {&resolved, tokens, &compilation->sources[request->source]};
        ta_check_bindings(&check);
        ta_check_functions(&check);
        ta_check_classes(&check);
        ta_check_calls(&check);
        ta_check_captures(&check);
        ta_resolve_report(&(ta_resolve_difference){.category = "source", .source = check.source,
            .scanner = tokens->count, .pass = resolved.reference_count});
    }
    if (compilation->arena.used > mark) ta_zero(compilation->arena.data + mark, compilation->arena.used - mark);
    compilation->arena.used = mark;
    return good;
}

#else
typedef int ta_resolve_check_unused;
#endif
