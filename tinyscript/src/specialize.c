/* Cross-function specializations planned after linked facts and before body scheduling. One
 * call-site plan is keyed by (source, resolved call index, target); identical plans for the
 * same target share one private specialized body, whose original typed and generic ABIs stay
 * untouched for every caller that does not use a plan. */
#include "compiler-internal.h"
#include "lower-tree.h"
#include "hints.h"

enum {
    TA_SPEC_VARIANTS_MAX = 64,
    TA_SPEC_VARIANT_COST_MAX = 262144,
    TA_SPEC_CANDIDATES_MAX = 1024,
    TA_SPEC_PLANS_MAX = 256,
};

typedef struct {
    uint32_t definition; /* UINT32_MAX before analysis. */
    uint32_t cost; /* Resolved work cost of the source body. */
    uint8_t parameter_count;
    const ta_ts_summary *shapes[TA_MAX_PARAMETERS];
    bool split[TA_MAX_PARAMETERS];
    bool optional[TA_MAX_PARAMETERS];
    bool needs_present[TA_MAX_PARAMETERS];
    uint32_t used[TA_MAX_PARAMETERS]; /* Shape fields the target reads, by field ordinal. */
} ta_spec_record_summary;

typedef struct {
    ta_compilation *compilation;
    ta_program *program;
    const ta_tree_unit *unit;
} ta_spec_context;

typedef struct {
    ta_source_tree view;
    ta_syntax_node function;
    ta_syntax_node parameters[TA_MAX_PARAMETERS];
    uint32_t parameter_count;
} ta_spec_function_ast;

typedef struct {
    uint32_t source, call, caller, target, cost;
    const ta_callback_edge *callbacks;
} ta_spec_candidate;

typedef struct {
    const ta_source_tree *tree;
    const ta_syntax_node *function;
    const ta_ts_summary *shape;
    uint32_t start;
    bool parameter_optional;
} ta_spec_use_query;

uint32_t ta_function_source_parameters(const ta_function *function)
{
    return function->specialization != NULL ? function->specialization->source_parameter_count : function->parameter_count;
}

uint8_t ta_function_source_type(const ta_function *function, uint32_t index)
{
    if (function->specialization != NULL && index < TA_MAX_PARAMETERS) {
        if (index < function->specialization->source_parameter_count) return function->parameter_types[index];
        return function->specialization->source_parameter_types[index];
    }
    return index < TA_MAX_PARAMETERS ? function->parameter_types[index] : TA_DYNAMIC;
}

static bool ta_spec_name_units(const ta_program *program, uint32_t reference, ta_bytes name)
{
    ta_bytes units;
    if (program == NULL || !ta_literal_utf16_at((ta_bytes){program->data.data, program->data.length}, reference, &units)) return false;
    uint8_t storage[256];
    ta_buffer decoded = {storage, sizeof storage, 0};
    if (!ta_identifier_string(name, &decoded)) return false;
    return ta_equal(units, (ta_bytes){decoded.data, decoded.length});
}

bool ta_specialization_layout_field(const ta_specialization_field_query *query, uint32_t *field)
{
    if (query == NULL || query->program == NULL || query->layout == NULL || field == NULL) return false;
    for (uint32_t at = 0; at < query->layout->count; ++at)
        if (ta_spec_name_units(query->program, query->layout->names[at], query->name)) {
            *field = at;
            return true;
        }
    return false;
}

static uint64_t ta_spec_hash_bytes(uint64_t hash, ta_bytes data)
{
    for (size_t at = 0; at < data.length; ++at)
        hash = (hash ^ data.data[at]) * UINT64_C(1099511628211);
    return hash;
}

static uint64_t ta_spec_hash_value(uint64_t hash, uint32_t value)
{
    for (uint32_t shift = 0; shift < 32; shift += 8)
        hash = (hash ^ ((value >> shift) & 0xffu)) * UINT64_C(1099511628211);
    return hash;
}

static uint64_t ta_spec_variant_key(const ta_specialization_variant *variant)
{
    uint64_t hash = UINT64_C(1469598103934665603);
    hash = ta_spec_hash_value(hash, variant->source);
    hash = ta_spec_hash_value(hash, variant->source_parameter_count);
    hash = ta_spec_hash_value(hash, variant->parameter_count);
    for (uint32_t p = 0; p < variant->parameter_count; ++p) hash = ta_spec_hash_value(hash, variant->parameter_types[p]);
    for (uint32_t p = 0; p < variant->source_parameter_count; ++p)
        hash = ta_spec_hash_value(hash, variant->source_parameter_types[p]);
    for (uint32_t p = 0; p < variant->source_parameter_count; ++p) {
        const ta_ts_summary *shape = variant->record_shapes[p];
        hash = ta_spec_hash_value(hash, shape != NULL ? p + 1u : 0u);
        if (shape == NULL) continue;
        hash = ta_spec_hash_value(hash, shape->count);
        for (uint32_t f = 0; f < shape->count; ++f) {
            const ta_ts_field *field = &shape->fields[f];
            hash = ta_spec_hash_bytes(hash, field->name);
            hash = ta_spec_hash_value(hash, (uint32_t)field->type | ((uint32_t)field->optional << 8) |
                ((uint32_t)field->parameter << 16));
        }
        hash = ta_spec_hash_value(hash, (uint32_t)variant->record_bases[p] |
            ((uint32_t)variant->record_optional[p] << 8) | ((uint32_t)variant->record_needs_present[p] << 16) |
            ((uint32_t)variant->record_presence[p] << 24));
        hash = ta_spec_hash_value(hash, variant->record_used[p]);
    }
    hash = ta_spec_hash_value(hash, variant->result.count);
    for (uint32_t f = 0; f < variant->result.count; ++f) hash = ta_spec_hash_value(hash, variant->result.types[f]);
    hash = ta_spec_hash_value(hash, variant->result.layout != NULL ? variant->result.layout->index + 1u : 0u);
    hash = ta_spec_hash_value(hash, variant->result.consumer);
    hash = ta_spec_hash_value(hash, variant->result.consumed);
    for (uint32_t f = 0; f < variant->result.consumed; ++f)
        hash = ta_spec_hash_value(hash, variant->result.fields[f]);
    hash = ta_spec_hash_value(hash, variant->result.member);
    hash = ta_spec_hash_value(hash, variant->callback_count);
    for (uint32_t c = 0; c < variant->callback_count; ++c) {
        const ta_callback_specialization *callback = &variant->callbacks[c];
        hash = ta_spec_hash_value(hash, callback->parameter);
        hash = ta_spec_hash_value(hash, callback->formal_binding);
        hash = ta_spec_hash_value(hash, callback->callback_source);
        hash = ta_spec_hash_value(hash, callback->callback_start);
        hash = ta_spec_hash_value(hash, callback->callback_closure);
        hash = ta_spec_hash_value(hash, callback->callback_entry);
        hash = ta_spec_hash_value(hash, callback->callback_parameters);
        hash = ta_spec_hash_value(hash, callback->environment_base);
        hash = ta_spec_hash_value(hash, callback->environment_count);
        hash = ta_spec_hash_value(hash, callback->capture_count);
        for (uint32_t k = 0; k < callback->capture_count; ++k) {
            hash = ta_spec_hash_value(hash, callback->captures[k].binding);
            hash = ta_spec_hash_value(hash, callback->captures[k].source);
        }
    }
    return hash;
}

static bool ta_spec_shape_equal(const ta_ts_summary *left, const ta_ts_summary *right)
{
    if (left == right) return true;
    if (left == NULL || right == NULL || left->kind != right->kind || left->count != right->count) return false;
    for (uint32_t f = 0; f < left->count; ++f) {
        const ta_ts_field *a = &left->fields[f], *b = &right->fields[f];
        if (!ta_equal(a->name, b->name) || a->type != b->type || a->optional != b->optional ||
            a->parameter != b->parameter) return false;
    }
    return true;
}

/* Full descriptor equality after a matching key: hash collisions must never share a body. */
bool ta_specialization_variant_equal(const ta_specialization_variant *left, const ta_specialization_variant *right)
{
    if (left == right) return true;
    if (left == NULL || right == NULL || left->source != right->source ||
        left->source_parameter_count != right->source_parameter_count ||
        left->parameter_count != right->parameter_count) return false;
    for (uint32_t p = 0; p < left->parameter_count; ++p)
        if (left->parameter_types[p] != right->parameter_types[p]) return false;
    for (uint32_t p = 0; p < left->source_parameter_count; ++p) {
        if (left->source_parameter_types[p] != right->source_parameter_types[p]) return false;
        if (left->record_bases[p] != right->record_bases[p] || left->record_optional[p] != right->record_optional[p] ||
            left->record_needs_present[p] != right->record_needs_present[p] ||
            left->record_presence[p] != right->record_presence[p] || left->record_used[p] != right->record_used[p] ||
            !ta_spec_shape_equal(left->record_shapes[p], right->record_shapes[p])) return false;
    }
    if (left->result.count != right->result.count || left->result.consumer != right->result.consumer ||
        left->result.consumed != right->result.consumed || left->result.member != right->result.member) return false;
    for (uint32_t f = 0; f < left->result.count; ++f)
        if (left->result.types[f] != right->result.types[f]) return false;
    for (uint32_t f = 0; f < left->result.consumed; ++f)
        if (left->result.fields[f] != right->result.fields[f]) return false;
    if ((left->result.layout == NULL) != (right->result.layout == NULL)) return false;
    if (left->result.layout != NULL && left->result.layout->index != right->result.layout->index) return false;
    if (left->callback_count != right->callback_count) return false;
    for (uint32_t c = 0; c < left->callback_count; ++c) {
        const ta_callback_specialization *a = &left->callbacks[c], *b = &right->callbacks[c];
        if (a->parameter != b->parameter || a->formal_binding != b->formal_binding ||
            a->callback_source != b->callback_source || a->callback_closure != b->callback_closure ||
            a->callback_entry != b->callback_entry || a->callback_parameters != b->callback_parameters ||
            a->environment_base != b->environment_base || a->environment_count != b->environment_count ||
            a->capture_count != b->capture_count) return false;
        for (uint32_t k = 0; k < a->capture_count; ++k)
            if (a->captures[k].binding != b->captures[k].binding ||
                a->captures[k].source != b->captures[k].source) return false;
    }
    return true;
}

static bool ta_spec_ast_parameters(ta_spec_function_ast *ast)
{
    ta_syntax_node parameters = ast->function;
    if (!ta_node_field(&parameters, TA_GRAMMAR_FIELD_parameters)) return false;
    if (ta_node_symbol(&parameters) == TA_GRAMMAR_identifier) {
        ast->parameters[0] = parameters;
        ast->parameter_count = 1;
        return true;
    }
    ta_syntax_node child = parameters;
    uint32_t count = 0;
    if (!ta_node_first(&child)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol != TA_GRAMMAR_formal_parameter && symbol != TA_GRAMMAR_rest_parameter) continue;
        if (ta_this_parameter(&child)) continue;
        if (count == TA_MAX_PARAMETERS) return false;
        ast->parameters[count++] = child;
    } while (ta_node_next(&child));
    ast->parameter_count = count;
    return true;
}

static bool ta_spec_chain_context_read(const ta_syntax *syntax, ta_syntax_node chain)
{
    ta_syntax_node at = chain;
    for (;;) {
        ta_grammar_field field = ta_field(syntax, (const tinyparse_tree_cursor *)&at.storage);
        ta_syntax_node parent = at;
        if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&parent.storage)) return true;
        ta_grammar_symbol symbol = ta_node_symbol(&parent);
        if (symbol == TA_GRAMMAR_parenthesized_expression || symbol == TA_GRAMMAR_type_assertion ||
            symbol == TA_GRAMMAR_relational_expression) {
            at = parent;
            continue;
        }
        if (symbol == TA_GRAMMAR_assignment_expression && field == TA_GRAMMAR_FIELD_left) return false;
        if (symbol == TA_GRAMMAR_update_expression) return false;
        if (symbol == TA_GRAMMAR_for_in_of && field == TA_GRAMMAR_FIELD_left) return false;
        if (symbol == TA_GRAMMAR_unary_expression) {
            ta_syntax_node operator = parent;
            if (ta_node_field(&operator, TA_GRAMMAR_FIELD_operator) && ta_node_symbol(&operator) == TA_GRAMMAR_kw_delete)
                return false;
        }
        return true;
    }
}

/* A parameter reference is a member read of a field in its annotation's record shape. The first
 * member read may be optional (`?.`) or plain (`.`), must name a field, and must not be a method
 * call or a write. */
static bool ta_spec_use_field_read(const ta_spec_use_query *query, bool *needs_present, uint32_t *field_used)
{
    ta_syntax_node id;
    if (!ta_node_at(query->tree->syntax, (ta_node_sought){query->start, TA_GRAMMAR_identifier, query->function}, &id))
        return false;
    ta_syntax_node chain = id;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&chain.storage)) return false;
    if (ta_node_symbol(&chain) != TA_GRAMMAR_member_or_call) return false;
    ta_syntax_node head = chain;
    if (!ta_node_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_start(&head) != query->start) return false;
    if (!ta_spec_chain_context_read(query->tree->syntax, chain)) return false;
    ta_syntax_node tail = chain, first = {0};
    for (bool more = ta_node_first(&tail); more; more = ta_node_next(&tail)) {
        if (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail) continue;
        first = tail;
        break;
    }
    if (first.syntax == NULL) return false;
    ta_syntax_node opening = first;
    if (!ta_node_first(&opening)) return false;
    bool optional_read = false;
    if (ta_node_symbol(&opening) == TA_GRAMMAR_TOKEN_QUESTION_DOT) optional_read = true;
    else if (ta_node_symbol(&opening) != TA_GRAMMAR_TOKEN_DOT) return false;
    ta_syntax_node property = first;
    if (!ta_node_field(&property, TA_GRAMMAR_FIELD_property) ||
        ta_node_symbol(&property) != TA_GRAMMAR_identifier_name) return false;
    /* A later call tail makes the member a method call whose receiver is the parameter. */
    ta_syntax_node later = first;
    while (ta_node_next(&later)) {
        if (ta_node_symbol(&later) != TA_GRAMMAR_call_tail) continue;
        ta_syntax_node part = later;
        if (!ta_node_first(&part)) continue;
        if (ta_node_symbol(&part) == TA_GRAMMAR_arguments || ta_node_symbol(&part) == TA_GRAMMAR_template_string)
            return false;
    }
    ta_bytes name = ta_node_text(query->tree, &property);
    for (uint32_t field = 0; field < query->shape->count; ++field)
        if (ta_resolve_same_name(query->shape->fields[field].name, name)) {
            if (query->parameter_optional && !optional_read) *needs_present = true;
            if (field_used != NULL) *field_used |= 1u << field;
            return true;
        }
    return false;
}

/* Resolved work of one function body: its references and calls, not source text length. */
static uint32_t ta_spec_body_cost(const ta_resolved_source *resolved, uint32_t own)
{
    uint32_t cost = 1;
    for (uint32_t r = 0; r < resolved->reference_count; ++r)
        if (resolved->references[r].function == own && cost <= TA_SPEC_VARIANT_COST_MAX) ++cost;
    for (uint32_t c = 0; c < resolved->call_count; ++c)
        if (resolved->calls[c].function == own && cost <= TA_SPEC_VARIANT_COST_MAX) ++cost;
    return cost;
}

/* The resolved-work cost of a target, also when record analysis skipped it (inferred results). */
static uint32_t ta_spec_target_cost(const ta_program *program, uint32_t target)
{
    if (target >= program->definitions) return 0;
    const ta_function *function = &program->functions[target];
    if (function->source >= program->source_capacity) return 0;
    const ta_source_facts *facts = program->sources[function->source];
    if (facts == NULL || facts->tree_facts == NULL) return 0;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
        sizeof *resolved->functions}, function->text_start);
    if (own == TA_RESOLVE_NONE) return 0;
    return ta_spec_body_cost(resolved, own);
}

static bool ta_spec_analyze_target(ta_spec_context *context, uint32_t target, ta_spec_record_summary *summary)
{
    ta_program *program = context->program;
    ta_compilation *compilation = context->compilation;
    summary->definition = target;
    if (target >= program->definitions) return true;
    const ta_function *function = &program->functions[target];
    if (function->specialization != NULL || function->generator || function->async || function->names_arguments ||
        function->infer_result || !ta_plain_parameters(function) || function->parameter_count == 0 ||
        function->parameter_count > TA_MAX_PARAMETERS || function->source >= compilation->source_count ||
        function->source >= program->source_capacity) return true;
    ta_source_facts *facts = program->sources[function->source];
    if (facts == NULL || facts->tree_facts == NULL) return true;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
        sizeof *resolved->functions}, function->text_start);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].sees_eval) return true;
    summary->cost = ta_spec_body_cost(resolved, own);
    const ta_resolved_relations *relations = &resolved->relations;
    if (relations->parameter_first == NULL || relations->parameter_count == NULL || relations->parameters == NULL ||
        own >= resolved->function_count || relations->parameter_count[own] != function->parameter_count) return true;
    if (!ta_tree_hold(context->unit, function->source)) return false;
    const ta_tree_source *held = ta_tree_held(context->unit);
    ta_spec_function_ast ast = {0};
    ast.view = (ta_source_tree){&held->syntax, held->text, held->source, facts};
    if (!ta_node_at(&held->syntax, (ta_node_sought){function->text_start,
            (ta_grammar_symbol)resolved->functions[own].symbol, NULL}, &ast.function)) return true;
    if (!ta_spec_ast_parameters(&ast) || ast.parameter_count != function->parameter_count) return true;
    summary->parameter_count = (uint8_t)function->parameter_count;
    bool any = false;
    for (uint32_t p = 0; p < function->parameter_count; ++p) {
        uint32_t binding = relations->parameters[relations->parameter_first[own] + p];
        if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->kind != TA_BIND_PARAMETER || entry->captured || entry->assigned || entry->redeclared) continue;
        ta_hint_node_query query = {&held->syntax, resolved, facts, held->text, &ast.parameters[p].storage};
        bool optional = false;
        const ta_ts_summary *shape = ta_hint_parameter_record_summary(&query, program->scratch, &optional);
        if (shape == NULL || shape->kind != TA_TS_SUMMARY_FIELDS || shape->count == 0 || shape->count > TA_LITERAL_FIELDS)
            continue;
        bool valid = true, needs_present = false, used = false;
        uint32_t fields_used = 0;
        for (uint32_t r = 0; r < resolved->reference_count && valid; ++r) {
            const ta_resolved_reference *reference = &resolved->references[r];
            if (reference->binding != binding) continue;
            if (reference->function != own) {
                valid = false;
                break;
            }
            ta_spec_use_query use = {&ast.view, &ast.function, shape, reference->start, optional};
            if (!ta_spec_use_field_read(&use, &needs_present, &fields_used)) valid = false;
            used = true;
        }
        if (!valid || !used) continue;
        summary->shapes[p] = shape;
        summary->split[p] = true;
        summary->optional[p] = optional;
        summary->needs_present[p] = needs_present;
        summary->used[p] = fields_used;
        any = true;
    }
    if (!any) for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) summary->shapes[p] = NULL;
    return true;
}

static bool ta_spec_candidate_less(const ta_spec_candidate *left, const ta_spec_candidate *right)
{
    if (left->cost != right->cost) return left->cost < right->cost;
    if (left->target != right->target) return left->target < right->target;
    if (left->source != right->source) return left->source < right->source;
    return left->call < right->call;
}

static void ta_spec_sort_candidates(ta_spec_candidate *candidates, uint32_t count)
{
    for (uint32_t at = 1; at < count; ++at) {
        ta_spec_candidate value = candidates[at];
        uint32_t slot = at;
        while (slot > 0 && ta_spec_candidate_less(&value, &candidates[slot - 1])) {
            candidates[slot] = candidates[slot - 1];
            --slot;
        }
        candidates[slot] = value;
    }
}

static bool ta_spec_build_record_variant(const ta_spec_record_summary *summary, ta_specialization_variant *variant)
{
    uint32_t source_count = summary->parameter_count;
    if (source_count == 0) return false;
    variant->source_parameter_count = (uint8_t)source_count;
    uint32_t hidden = source_count;
    for (uint32_t p = 0; p < source_count; ++p) {
        variant->record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
        variant->record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
        if (summary->shapes[p] == NULL) continue;
        const ta_ts_summary *shape = summary->shapes[p];
        if (hidden + shape->count > TA_MAX_PARAMETERS) return false;
        variant->record_shapes[p] = shape;
        variant->record_bases[p] = (uint8_t)hidden;
        variant->record_optional[p] = summary->optional[p] ? 1 : 0;
        variant->record_needs_present[p] = summary->needs_present[p] ? 1 : 0;
        variant->record_used[p] = summary->used[p];
        /* The source slot carries undefined: the variant reads only hidden field slots. */
        variant->parameter_types[p] = TA_DYNAMIC;
        for (uint32_t f = 0; f < shape->count; ++f) {
            uint8_t lane = TA_DYNAMIC;
            if ((summary->used[p] & (1u << f)) != 0 &&
                (shape->fields[f].type == TA_NUMBER || shape->fields[f].type == TA_BOOLEAN) &&
                (!summary->optional[p] || summary->needs_present[p])) lane = shape->fields[f].type;
            variant->parameter_types[hidden] = lane;
            ++hidden;
        }
    }
    for (uint32_t p = 0; p < source_count; ++p) {
        if (variant->record_shapes[p] == NULL || !variant->record_optional[p] || variant->record_needs_present[p]) continue;
        if (hidden >= TA_MAX_PARAMETERS) return false;
        variant->record_presence[p] = (uint8_t)hidden;
        variant->parameter_types[hidden] = TA_BOOLEAN;
        ++hidden;
    }
    variant->parameter_count = (uint8_t)hidden;
    return true;
}

ta_specialization_variant *ta_specialization_variant_create(ta_program *program, uint32_t source, uint32_t cost)
{
    if (program == NULL || source >= program->definitions || cost == 0) return NULL;
    ta_specialization_variant *variant = ta_allocate(program->scratch, sizeof *variant, _Alignof(ta_specialization_variant));
    if (variant == NULL) return NULL;
    *variant = (ta_specialization_variant){.source = source, .definition = UINT32_MAX, .cost = cost};
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) {
        variant->record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
        variant->record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
    }
    return variant;
}

ta_specialization_variant *ta_specialization_variant_create_entry(ta_program *program, uint32_t closure, uint32_t cost)
{
    if (program == NULL || closure == 0 || closure > program->closure_count || cost == 0) return NULL;
    const ta_function *callback = &program->closures[closure - 1]->source;
    if (callback->parameter_count > TA_SOURCE_PARAMETERS) return NULL;
    ta_specialization_variant *variant = ta_allocate(program->scratch, sizeof *variant, _Alignof(ta_specialization_variant));
    if (variant == NULL) return NULL;
    *variant = (ta_specialization_variant){.source = program->definitions + closure - 1, .definition = UINT32_MAX,
        .cost = cost, .closure = closure};
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) {
        variant->record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
        variant->record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
    }
    variant->source_parameter_count = (uint8_t)callback->parameter_count;
    for (uint32_t p = 0; p < callback->parameter_count; ++p) {
        variant->source_parameter_types[p] = callback->parameter_types[p];
        variant->parameter_types[p] = TA_DYNAMIC;
    }
    return variant;
}

bool ta_specialization_variant_ready(ta_program *program, ta_specialization_variant *variant)
{
    if (program == NULL || variant == NULL || variant->parameter_count > TA_MAX_PARAMETERS) return false;
    const ta_function *template = NULL;
    if (variant->closure != 0) {
        if (variant->closure > program->closure_count) return false;
        template = &program->closures[variant->closure - 1]->source;
    } else {
        if (variant->source >= program->definitions) return false;
        template = &program->functions[variant->source];
    }
    if (!ta_reserve_functions(program, program->function_count + 1)) return false;
    ta_function copy = *template;
    copy.specialization = variant;
    if (variant->closure == 0 && template->infer_result) {
        /* The source's optimistic scalar result is settled when its own body is lowered; a
         * private variant lowers its own body, so its result starts dynamic. */
        copy.result_type = TA_DYNAMIC;
        copy.result_contract = 0;
        copy.result_optional = 0;
    }
    copy.summary = NULL;
    copy.inline_body = NULL;
    copy.code = (ta_bytes){0};
    copy.bc_code = (ta_bytes){0};
    copy.more_local_types = NULL;
    copy.local_count = 0;
    copy.frame_full = false;
    ta_zero(copy.local_types, sizeof copy.local_types);
    copy.exported = false;
    copy.rebound = false;
    copy.closure_entry = false;
    copy.wrapper = false;
    copy.infer_result = false;
    copy.inferred_parameters = 0;
    copy.arguments_main = false;
    copy.script = false;
    copy.declarations_only = false;
    copy.evaluator = 0;
    copy.parameter_forms = NULL;
    copy.rest_parameter = 0;
    copy.names_arguments = false;
    copy.parameter_count = variant->parameter_count;
    ta_zero(copy.parameter_types, sizeof copy.parameter_types);
    for (uint32_t p = 0; p < variant->parameter_count; ++p) copy.parameter_types[p] = variant->parameter_types[p];
    copy.result_shape = NULL;
    if (variant->closure != 0) {
        copy.name = (ta_bytes){0};
        copy.result_type = template->result_contract ? template->result_contract : TA_DYNAMIC;
        copy.result_contract = template->result_contract;
        copy.result_optional = template->result_optional;
        for (uint32_t p = variant->source_parameter_count; p < variant->parameter_count; ++p)
            copy.parameters[p] = (ta_bytes){0};
    } else if (variant->result.count > 1) {
        copy.result_type = TA_VOID;
        copy.result_shape = ta_ir_result_shape_make(program->scratch, variant->result.count, variant->result.types);
        if (copy.result_shape == NULL) return false;
    }
    variant->definition = program->function_count;
    program->functions[program->function_count++] = copy;
    ++program->specialization_variant_count;
    if (program->arity < variant->parameter_count) program->arity = variant->parameter_count;
    return true;
}

/* A helper variant with known callbacks: source slots first, then the callback capture handles.
 * Record splitting is skipped on callback edges, so the environment slots follow the source
 * parameters directly (record variants keep their hidden fields and presence slots before any
 * callback environment in the shared ABI). */
static bool ta_spec_build_callback_variant(const ta_callback_edge *edge, const ta_function *target,
                                           ta_specialization_variant *variant)
{
    uint32_t source_count = target->parameter_count;
    if (source_count == 0 || source_count > TA_SOURCE_PARAMETERS || edge == NULL || edge->callback_count == 0) return false;
    variant->source_parameter_count = (uint8_t)source_count;
    for (uint32_t p = 0; p < source_count; ++p) {
        variant->source_parameter_types[p] = target->parameter_types[p];
        variant->parameter_types[p] = target->parameter_types[p];
        variant->record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
        variant->record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
    }
    uint32_t hidden = source_count;
    variant->callbacks = edge->callbacks;
    variant->callback_count = edge->callback_count;
    for (uint32_t c = 0; c < variant->callback_count; ++c) {
        ta_callback_specialization *callback = &variant->callbacks[c];
        if (callback->callback_closure == 0 || callback->capture_count > TA_SOURCE_PARAMETERS) return false;
        if (hidden + callback->capture_count > TA_SOURCE_PARAMETERS) return false;
        callback->environment_base = (uint8_t)hidden;
        callback->environment_count = callback->capture_count;
        for (uint32_t k = 0; k < callback->capture_count; ++k) variant->parameter_types[hidden++] = TA_BOOLEAN;
    }
    variant->parameter_count = (uint8_t)hidden;
    return true;
}

bool ta_specialization_plan(ta_compilation *compilation, ta_program *program, const struct ta_tree_unit *unit)
{
    if (compilation == NULL || program == NULL || unit == NULL || program->linked || program->script_entries) return true;
    uint32_t definitions = program->definitions;
    if (definitions == 0 || compilation->source_count == 0) return true;
    ta_spec_record_summary *summaries = ta_allocate(program->scratch,
        (size_t)definitions * sizeof *summaries, _Alignof(ta_spec_record_summary));
    ta_spec_candidate *candidates = ta_allocate(program->scratch,
        (size_t)TA_SPEC_CANDIDATES_MAX * sizeof *candidates, _Alignof(ta_spec_candidate));
    ta_callback_target *targets = ta_allocate(program->scratch,
        (size_t)definitions * sizeof *targets, _Alignof(ta_callback_target));
    if (summaries == NULL || candidates == NULL || targets == NULL) return true;
    ta_zero(summaries, (size_t)definitions * sizeof *summaries);
    ta_zero(targets, (size_t)definitions * sizeof *targets);
    for (uint32_t t = 0; t < definitions; ++t) summaries[t].definition = UINT32_MAX;
    ta_spec_context context = {compilation, program, unit};
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_source_facts *facts = s < program->source_capacity ? program->sources[s] : NULL;
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t c = 0; c < resolved->call_count; ++c) {
            const ta_resolved_call *edge = &resolved->calls[c];
            if (edge->construct || edge->optional || edge->tagged || edge->direct_eval || edge->first != edge->end ||
                edge->reference >= resolved->reference_count) continue;
            uint32_t binding = resolved->references[edge->reference].binding;
            if (binding == TA_RESOLVE_NONE) continue;
            uint32_t target = ta_callable_definition((ta_callable_source){program, s, resolved}, binding);
            if (target == UINT32_MAX || target >= definitions) continue;
            if (summaries[target].definition == UINT32_MAX &&
                !ta_spec_analyze_target(&context, target, &summaries[target])) return false;
            if (targets[target].state == 0 &&
                !ta_callback_target_analyze(&(ta_callback_target_request){unit, program, target, &targets[target]}))
                return false;
        }
    }
    ta_callback_edge *callback_edges = NULL;
    if (!ta_callback_plan_edges(&(ta_callback_plan_request){unit, program, targets, &callback_edges})) return false;
    uint32_t candidate_count = 0;
    for (uint32_t s = 0; s < compilation->source_count && candidate_count < TA_SPEC_CANDIDATES_MAX; ++s) {
        ta_source_facts *facts = s < program->source_capacity ? program->sources[s] : NULL;
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t c = 0; c < resolved->call_count && candidate_count < TA_SPEC_CANDIDATES_MAX; ++c) {
            const ta_resolved_call *edge = &resolved->calls[c];
            if (edge->construct || edge->optional || edge->tagged || edge->direct_eval || edge->first != edge->end ||
                edge->reference >= resolved->reference_count) continue;
            uint32_t binding = resolved->references[edge->reference].binding;
            if (binding == TA_RESOLVE_NONE) continue;
            uint32_t target = ta_callable_definition((ta_callable_source){program, s, resolved}, binding);
            if (target == UINT32_MAX || target >= definitions) continue;
            const ta_spec_record_summary *summary = &summaries[target];
            bool split = false;
            for (uint32_t p = 0; p < TA_MAX_PARAMETERS && !split; ++p) split = summary->shapes[p] != NULL;
            const ta_callback_edge *callbacks = NULL;
            for (const ta_callback_edge *candidate = callback_edges; candidate != NULL; candidate = candidate->next)
                if (candidate->source == s && candidate->call == c && candidate->target == target) {
                    callbacks = candidate;
                    break;
                }
            if (!split && callbacks == NULL) continue;
            uint32_t cost = summary->cost;
            if (cost == 0 && callbacks != NULL) cost = ta_spec_target_cost(program, target);
            if (cost == 0 || cost > TA_SPEC_VARIANT_COST_MAX) continue;
            candidates[candidate_count++] = (ta_spec_candidate){.source = s, .call = c, .caller = edge->function,
                .target = target, .cost = cost, .callbacks = callbacks};
        }
    }
    if (candidate_count == 0) return true;
    ta_spec_sort_candidates(candidates, candidate_count);
    uint32_t total_cost = 0;
    for (uint32_t at = 0; at < candidate_count && program->call_specialization_count < TA_SPEC_PLANS_MAX; ++at) {
        const ta_spec_candidate *candidate = &candidates[at];
        const ta_spec_record_summary *summary = &summaries[candidate->target];
        ta_specialization_variant wanted = {0};
        wanted.source = candidate->target;
        for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) {
            wanted.record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
            wanted.record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
        }
        const ta_function *target = &program->functions[candidate->target];
        for (uint32_t p = 0; p < target->parameter_count; ++p) {
            wanted.source_parameter_types[p] = target->parameter_types[p];
            wanted.parameter_types[p] = target->parameter_types[p];
        }
        if (candidate->callbacks != NULL) {
            if (!ta_spec_build_callback_variant(candidate->callbacks, target, &wanted)) continue;
        } else if (!ta_spec_build_record_variant(summary, &wanted)) continue;
        wanted.key = ta_spec_variant_key(&wanted);
        ta_specialization_variant *variant = NULL;
        for (ta_specialization_variant *existing = program->specialization_variants; existing != NULL; existing = existing->next)
            if (existing->closure == 0 && wanted.closure == 0 && existing->source == wanted.source &&
                existing->key == wanted.key && ta_specialization_variant_equal(existing, &wanted)) {
                variant = existing;
                break;
            }
        if (variant == NULL) {
            uint32_t needed = 1u + (uint32_t)wanted.callback_count;
            if (program->specialization_variant_count + needed > TA_SPEC_VARIANTS_MAX ||
                candidate->cost > TA_SPEC_VARIANT_COST_MAX ||
                candidate->cost > TA_SPEC_VARIANT_COST_MAX / needed) continue;
            uint32_t block_cost = candidate->cost * needed;
            if (total_cost > TA_SPEC_VARIANT_COST_MAX - block_cost) continue;
            variant = ta_specialization_variant_create(program, wanted.source, candidate->cost);
            if (variant == NULL) continue;
            uint32_t source_definition = variant->source;
            uint32_t definition = variant->definition;
            uint32_t cost = variant->cost;
            *variant = wanted;
            variant->source = source_definition;
            variant->definition = definition;
            variant->cost = cost;
            variant->next = program->specialization_variants;
            program->specialization_variants = variant;
            if (!ta_specialization_variant_ready(program, variant)) {
                program->specialization_variants = variant->next;
                continue;
            }
            total_cost += candidate->cost;
            bool entries_ready = true;
            for (uint32_t c = 0; c < variant->callback_count; ++c) {
                ta_callback_specialization *callback = &variant->callbacks[c];
                if (callback->callback_closure == 0 || callback->callback_entry != 0) continue;
                if (program->specialization_variant_count >= TA_SPEC_VARIANTS_MAX ||
                    total_cost > TA_SPEC_VARIANT_COST_MAX - candidate->cost) {
                    entries_ready = false;
                    break;
                }
                ta_specialization_variant *entry = ta_specialization_variant_create_entry(program,
                    callback->callback_closure, candidate->cost);
                if (entry == NULL) {
                    entries_ready = false;
                    break;
                }
                entry->callback_entry = callback;
                entry->parameter_count = (uint8_t)(callback->callback_parameters + callback->capture_count);
                for (uint32_t k = 0; k < callback->capture_count; ++k)
                    entry->parameter_types[callback->callback_parameters + k] = TA_BOOLEAN;
                entry->next = program->specialization_variants;
                program->specialization_variants = entry;
                if (!ta_specialization_variant_ready(program, entry)) {
                    program->specialization_variants = entry->next;
                    entries_ready = false;
                    break;
                }
                callback->callback_entry = entry->definition;
                total_cost += candidate->cost;
            }
            if (!entries_ready) {
                variant->callback_count = 0;
                variant->callbacks = NULL;
                continue;
            }
        }
        ta_call_specialization *plan = ta_allocate(program->scratch, sizeof *plan, _Alignof(ta_call_specialization));
        if (plan == NULL) continue;
        *plan = (ta_call_specialization){.next = program->call_specializations, .source = candidate->source,
            .call = candidate->call, .caller = candidate->caller, .target = candidate->target,
            .variant = variant->definition, .flags = candidate->callbacks != NULL ? TA_SPECIALIZATION_CALLBACK :
                TA_SPECIALIZATION_RECORD, .callbacks = variant->callbacks, .callback_count = variant->callback_count};
        program->call_specializations = plan;
        ++program->call_specialization_count;
    }
    return true;
}

const ta_call_specialization *ta_call_specialization_for(const ta_call_specialization_request *request)
{
    if (request == NULL || request->program == NULL) return NULL;
    for (const ta_call_specialization *plan = request->program->call_specializations; plan != NULL; plan = plan->next)
        if (plan->source == request->source && plan->call == request->call && plan->target == request->target)
            return plan;
    return NULL;
}
