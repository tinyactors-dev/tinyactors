/* Cross-function specializations planned after linked facts and before body scheduling. One
 * combined plan is keyed by target and equivalent specialization facts; equivalent edges share
 * a compact plan and a dense per-source resolved-call index of plan IDs (zero: none). Distinct
 * private bodies are bounded; uses of an existing body are never budgeted. */
#include "compiler-internal.h"
#include "lower-tree.h"
#include "hints.h"

enum {
    TA_SPEC_VARIANTS_MAX = 64,
    TA_SPEC_VARIANT_COST_MAX = 262144,
};

typedef struct {
    uint32_t definition; /* UINT32_MAX before analysis. */
    uint32_t cost; /* Resolved work cost of the source body. */
    uint8_t parameter_count;
    const ta_ts_summary *shapes[TA_MAX_PARAMETERS];
    bool optional[TA_MAX_PARAMETERS];
    bool needs_present[TA_MAX_PARAMETERS];
    uint32_t used[TA_MAX_PARAMETERS]; /* Shape fields the target reads, by field ordinal. */
    const uint32_t *dependencies; /* Resolved call IDs forwarding split source parameters. */
    uint32_t dependency_count;
} ta_spec_record_summary;

typedef struct {
    uint32_t definition;
    const ta_spec_record_summary *summary; /* NULL when the target has no record split. */
} ta_spec_summary_entry;

typedef struct {
    ta_spec_summary_entry *entries;
    uint32_t count, capacity;
} ta_spec_summary_cache;

typedef struct {
    uint32_t target;
    const ta_spec_record_summary *summary;
} ta_spec_summary_query;

typedef struct ta_spec_result_cache ta_spec_result_cache;

/* One resolved source's references grouped by binding: references[first[binding] .. first[binding + 1])
 * are the reference indices for that binding, in increasing reference order. Built on demand and
 * shared by the result consumer and the record-parameter scans. */
typedef struct {
    const ta_resolved_source *resolved;
    uint32_t *first;
    uint32_t *references;
} ta_spec_binding_index;

typedef struct {
    const uint32_t *indices;
    uint32_t count;
} ta_spec_binding_uses;

typedef struct {
    ta_compilation *compilation;
    ta_program *program;
    const ta_tree_unit *unit;
    ta_spec_result_cache *results;
    ta_spec_binding_index *binding_indexes; /* Per source, built on demand. */
} ta_spec_context;

typedef struct {
    ta_spec_context *context;
    const ta_resolved_source *resolved;
    uint32_t source;
} ta_spec_binding_query;

/* A target whose every return is the same plain record literal of fixed keys, in order. */
typedef struct {
    uint32_t definition; /* UINT32_MAX before analysis. */
    uint8_t count;
    uint8_t types[TA_LITERAL_FIELDS];
    ta_bytes names[TA_LITERAL_FIELDS];
    const ta_image_layout *layout;
} ta_spec_result_summary;

/* A direct return call recorded while the target's body was walked once. */
typedef struct {
    uint32_t call, definition;
} ta_spec_result_return;

enum { TA_SPEC_RESULT_UNSEEN = 0, TA_SPEC_RESULT_ACTIVE, TA_SPEC_RESULT_DONE, TA_SPEC_RESULT_FAILED };
enum { TA_SPEC_RESULT_MODE_NONE = 0, TA_SPEC_RESULT_MODE_LITERAL, TA_SPEC_RESULT_MODE_CALL,
       TA_SPEC_RESULT_MODE_DECLINED };

typedef struct {
    uint32_t definition;
    ta_spec_result_summary *summary; /* NULL when the target has no multi-result literal. */
    ta_spec_result_return *returns; /* Direct return-call edges from the single body walk. */
    ta_bytes names[TA_LITERAL_FIELDS]; /* LITERAL: the record's field names. */
    uint32_t return_count, return_capacity;
    uint32_t next_return; /* Worklist cursor over returns. */
    uint8_t count, mode, state;
} ta_spec_result_entry;

struct ta_spec_result_cache {
    ta_spec_result_entry *entries; /* Append-only: an entry's index is its stable ID. */
    uint32_t *order; /* Entry IDs sorted by definition, for binary lookup. */
    uint32_t *work; /* Iterative analysis worklist of stable entry IDs. */
    uint32_t count, capacity, work_count, work_capacity;
};

typedef struct {
    ta_spec_context *context;
    uint32_t source;
    const ta_resolved_source *resolved;
    const ta_resolved_call *edge;
    const ta_spec_result_summary *summary;
    ta_result_consumer *consumer;
} ta_spec_consumer_request;

typedef struct {
    ta_syntax_node parent;
    ta_grammar_field field;
} ta_spec_parent;

typedef struct {
    ta_source_tree view;
    ta_syntax_node function;
    ta_syntax_node parameters[TA_MAX_PARAMETERS];
    uint32_t parameter_count;
} ta_spec_function_ast;

typedef struct {
    uint32_t source;      /* Target definition index. */
    uint32_t call_source; /* Caller source index of the representative edge. */
    uint32_t call;        /* Resolved call index of the representative edge. */
    uint32_t cost;
    uint32_t order;       /* Discovery order for deterministic ties. */
    uint64_t key;
} ta_spec_selection_entry;

typedef struct {
    ta_spec_selection_entry *entries;
    uint32_t count, capacity;
} ta_spec_selection;

typedef struct {
    ta_program *program;
    uint32_t target;
    const ta_spec_record_summary *summary;
    const ta_callback_edge *callbacks;
    const ta_spec_result_summary *result;
} ta_spec_variant_request;

typedef struct {
    const ta_callback_edge ***sources;
    uint32_t *counts;
    uint32_t source_count;
} ta_callback_edge_index;

typedef struct {
    uint32_t source, call, call_count, plan_id;
} ta_spec_assignment;

/* One resolved call's borrowed edge and proven target facts, shared by specialization planning,
 * record-parameter forwarding and result analysis. */
typedef struct {
    const ta_resolved_call *call; /* Borrowed resolved call; its definition is the canonical target. */
    uint32_t source, index; /* Source and resolved call index. */
    bool receiver_independent; /* A member target that never reads this/super or eval. */
} ta_spec_call_edge;

typedef struct {
    const ta_program *program;
    const ta_resolved_source *resolved;
    uint32_t source, call;
} ta_spec_edge_request;

typedef struct {
    ta_spec_context *context;
    const ta_resolved_source *resolved;
    ta_spec_summary_cache *summaries;
    const ta_callback_edge_index *callback_index;
    uint32_t source, call;
} ta_spec_edge_query;

typedef enum {
    TA_SPEC_EDGE_SKIP,
    TA_SPEC_EDGE_WANTED,
    TA_SPEC_EDGE_FAILED
} ta_spec_edge_outcome;

typedef struct {
    ta_spec_call_edge edge;
    ta_specialization_variant wanted;
    const ta_callback_edge *callbacks;
    ta_result_consumer result;
    bool has_result;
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
    hash = ta_spec_hash_value(hash, variant->callback_count);
    for (uint32_t c = 0; c < variant->callback_count; ++c) {
        const ta_callback_specialization *callback = &variant->callbacks[c];
        hash = ta_spec_hash_value(hash, callback->parameter);
        hash = ta_spec_hash_value(hash, callback->formal_binding);
        hash = ta_spec_hash_value(hash, callback->callback_source);
        hash = ta_spec_hash_value(hash, callback->callback_start);
        hash = ta_spec_hash_value(hash, callback->callback_closure);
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
    if (left->result.count != right->result.count) return false;
    for (uint32_t f = 0; f < left->result.count; ++f)
        if (left->result.types[f] != right->result.types[f]) return false;
    if ((left->result.layout == NULL) != (right->result.layout == NULL)) return false;
    if (left->result.layout != NULL && left->result.layout->index != right->result.layout->index) return false;
    if (left->callback_count != right->callback_count) return false;
    for (uint32_t c = 0; c < left->callback_count; ++c) {
        const ta_callback_specialization *a = &left->callbacks[c], *b = &right->callbacks[c];
        if (a->parameter != b->parameter || a->formal_binding != b->formal_binding ||
            a->callback_source != b->callback_source || a->callback_start != b->callback_start ||
            a->callback_closure != b->callback_closure || a->callback_parameters != b->callback_parameters ||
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
    bool container = false;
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
        if (symbol == TA_GRAMMAR_array || symbol == TA_GRAMMAR_array_element ||
            symbol == TA_GRAMMAR_object || symbol == TA_GRAMMAR_object_member ||
            symbol == TA_GRAMMAR_pair || symbol == TA_GRAMMAR_spread_element) {
            container = true;
            at = parent;
            continue;
        }
        if (symbol == TA_GRAMMAR_assignment_expression && field == TA_GRAMMAR_FIELD_left) return false;
        if (symbol == TA_GRAMMAR_update_expression) return container;
        if (symbol == TA_GRAMMAR_for_in_of && field == TA_GRAMMAR_FIELD_left) return false;
        if (symbol == TA_GRAMMAR_unary_expression || symbol == TA_GRAMMAR_prefixed_unary_expression) {
            if (container) return true;
            ta_syntax_node operator = parent;
            if (ta_node_field(&operator, TA_GRAMMAR_FIELD_operator) && ta_node_symbol(&operator) == TA_GRAMMAR_kw_delete)
                return false;
        }
        return true;
    }
}

/* A parameter reference is a member read of a field. The first member read may be optional
 * (`?.`) or plain (`.`), must name a field, and must not be a method call or a write. */
static bool ta_spec_use_read_name(const ta_spec_use_query *query, ta_bytes *name, bool *optional_read)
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
    bool optional = false;
    if (ta_node_symbol(&opening) == TA_GRAMMAR_TOKEN_QUESTION_DOT) optional = true;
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
    *name = ta_node_text(query->tree, &property);
    *optional_read = optional;
    return true;
}

/* A parameter reference is a member read of a field in its record shape. */
static bool ta_spec_use_field_read(const ta_spec_use_query *query, bool *needs_present, uint32_t *field_used)
{
    ta_bytes name;
    bool optional_read;
    if (!ta_spec_use_read_name(query, &name, &optional_read)) return false;
    for (uint32_t field = 0; field < query->shape->count; ++field)
        if (ta_resolve_same_name(query->shape->fields[field].name, name)) {
            if (query->parameter_optional && !optional_read) *needs_present = true;
            if (field_used != NULL) *field_used |= 1u << field;
            return true;
        }
    return false;
}

/* The value expression of a return statement, after `return` and before the semicolon. */
static bool ta_spec_return_argument(ta_syntax_node statement, ta_syntax_node *argument)
{
    ta_syntax_node child = statement;
    if (!ta_node_first(&child)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (symbol == TA_GRAMMAR_kw_return || symbol == TA_GRAMMAR_semi || symbol == TA_GRAMMAR_TOKEN_SEMICOLON) continue;
        *argument = child;
        return true;
    } while (ta_node_next(&child));
    return false;
}

static bool ta_spec_function_boundary(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_arrow_function || symbol == TA_GRAMMAR_function_expression ||
        symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_method_definition ||
        symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression;
}

static bool ta_spec_skip_object_symbol(ta_grammar_symbol symbol)
{
    return ta_trivia_symbol(symbol) || symbol == TA_GRAMMAR_TOKEN_LEFT_BRACE ||
        symbol == TA_GRAMMAR_TOKEN_RIGHT_BRACE || symbol == TA_GRAMMAR_TOKEN_COMMA;
}

/* A plain data member's fixed key: shorthand identifier or pair with an identifier key. */
static bool ta_spec_object_member_key(const ta_source_tree *view, ta_syntax_node member, ta_bytes *name)
{
    ta_syntax_node child = member;
    if (!ta_node_first(&child)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&child);
    if (symbol == TA_GRAMMAR_identifier) {
        *name = ta_node_text(view, &child);
        return name->length != 0;
    }
    if (symbol != TA_GRAMMAR_pair) return false;
    ta_syntax_node key = child;
    if (!ta_node_field(&key, TA_GRAMMAR_FIELD_key)) return false;
    if (ta_node_symbol(&key) == TA_GRAMMAR_property_key && !ta_node_first(&key)) return false;
    if (ta_node_symbol(&key) != TA_GRAMMAR_identifier_name) return false;
    *name = ta_node_text(view, &key);
    return name->length != 0;
}

typedef struct {
    const ta_source_tree *view;
    ta_syntax_node object;
    ta_bytes *names;
    uint32_t *count;
} ta_spec_object_keys_query;

/* The keys of a return literal in field order: distinct, fixed identifier keys, 1..TA_LITERAL_FIELDS. */
static bool ta_spec_object_keys(const ta_spec_object_keys_query *query)
{
    uint32_t count = 0;
    ta_syntax_node child = query->object;
    if (!ta_node_first(&child)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (ta_spec_skip_object_symbol(symbol)) continue;
        if (symbol != TA_GRAMMAR_object_member || count == TA_LITERAL_FIELDS) return false;
        ta_bytes name = {0};
        if (!ta_spec_object_member_key(query->view, child, &name)) return false;
        for (uint32_t at = 0; at < count; ++at)
            if (ta_resolve_same_name(query->names[at], name)) return false;
        query->names[count++] = name;
    } while (ta_node_next(&child));
    *query->count = count;
    return count != 0;
}

static bool ta_spec_last_statement(ta_syntax_node body, ta_syntax_node *last)
{
    bool found = false;
    ta_syntax_node child = body;
    if (!ta_node_first(&child)) return false;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&child);
        if (ta_trivia_symbol(symbol) || symbol == TA_GRAMMAR_TOKEN_LEFT_BRACE ||
            symbol == TA_GRAMMAR_TOKEN_RIGHT_BRACE || symbol == TA_GRAMMAR_TOKEN_SEMICOLON ||
            symbol == TA_GRAMMAR_semi) continue;
        *last = child;
        found = true;
    } while (ta_node_next(&child));
    return found;
}

/* The member or call chain whose bare head identifier starts at offset, or false. */
static bool ta_spec_chain_at(const ta_syntax *syntax, uint32_t offset, ta_syntax_node *out)
{
    ta_syntax_node identifier;
    if (!ta_node_at(syntax, (ta_node_sought){offset, TA_GRAMMAR_identifier, NULL}, &identifier)) return false;
    ta_syntax_node at = identifier;
    if (!tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&at.storage)) return false;
    if (ta_node_symbol(&at) != TA_GRAMMAR_member_or_call) return false;
    ta_syntax_node head = at;
    if (!ta_node_field(&head, TA_GRAMMAR_FIELD_head) || ta_node_symbol(&head) != TA_GRAMMAR_identifier ||
        ta_node_start(&head) != offset) return false;
    *out = at;
    return true;
}

/* The chain's call tail that applies arguments, not a method member or property read. */
static bool ta_spec_call_tail(ta_syntax_node chain, ta_syntax_node *out)
{
    ta_syntax_node child = chain;
    if (!ta_node_first(&child)) return false;
    do {
        if (ta_node_symbol(&child) != TA_GRAMMAR_call_tail) continue;
        ta_syntax_node opening = child;
        if (ta_node_first(&opening) && ta_node_symbol(&opening) == TA_GRAMMAR_arguments) {
            *out = child;
            return true;
        }
    } while (ta_node_next(&child));
    return false;
}

static bool ta_spec_result_name(const ta_spec_result_summary *summary, ta_bytes name, uint32_t *ordinal)
{
    for (uint32_t at = 0; at < summary->count; ++at)
        if (ta_resolve_same_name(summary->names[at], name)) {
            *ordinal = at;
            return true;
        }
    return false;
}

typedef struct {
    const ta_syntax *syntax;
    const ta_source_tree *view;
    uint32_t offset;
    const ta_spec_result_summary *summary;
    uint32_t *ordinal;
} ta_spec_member_query;

/* A plain read of one field of the result through a local alias: the identifier starts the chain,
 * the chain has one plain member tail, no call tail, and the field names a result field. */
static bool ta_spec_member_read(const ta_spec_member_query *query)
{
    ta_syntax_node chain;
    if (!ta_spec_chain_at(query->syntax, query->offset, &chain)) return false;
    if (!ta_spec_chain_context_read(query->syntax, chain)) return false;
    ta_syntax_node child = chain;
    if (!ta_node_first(&child)) return false;
    uint32_t tails = 0;
    do {
        if (ta_node_symbol(&child) != TA_GRAMMAR_call_tail) continue;
        if (++tails > 1) return false;
        ta_syntax_node opening = child;
        if (!ta_node_first(&opening) || ta_node_symbol(&opening) != TA_GRAMMAR_TOKEN_DOT) return false;
        ta_syntax_node property = child;
        if (!ta_node_field(&property, TA_GRAMMAR_FIELD_property) ||
            ta_node_symbol(&property) != TA_GRAMMAR_identifier_name) return false;
        if (!ta_spec_result_name(query->summary, ta_node_text(query->view, &property), query->ordinal)) return false;
    } while (ta_node_next(&child));
    return tails == 1;
}

static bool ta_spec_parent_node(const ta_syntax *syntax, ta_syntax_node node, ta_spec_parent *out)
{
    out->parent = node;
    out->field = ta_field(syntax, (const tinyparse_tree_cursor *)&node.storage);
    return tinyparse_tree_cursor_goto_parent((tinyparse_tree_cursor *)&out->parent.storage) != 0;
}

static bool ta_spec_return_call_edge(const ta_syntax *syntax, const ta_resolved_source *resolved,
    uint32_t call_index);

/* The resolved call a return argument is, after erasing parentheses and type assertions, or
 * UINT32_MAX when the argument is not exactly a direct call. */
static uint32_t ta_spec_argument_call(const ta_syntax *syntax, const ta_resolved_source *resolved,
    ta_syntax_node argument)
{
    ta_syntax_node at = argument;
    for (;;) {
        ta_grammar_symbol symbol = ta_node_symbol(&at);
        if (symbol == TA_GRAMMAR_parenthesized_expression) {
            ta_syntax_node child = at;
            if (!ta_node_first(&child)) return UINT32_MAX;
            while (ta_trivia_symbol(ta_node_symbol(&child)) ||
                   ta_node_symbol(&child) == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS)
                if (!ta_node_next(&child)) return UINT32_MAX;
            at = child;
            continue;
        }
        if (symbol == TA_GRAMMAR_type_assertion) {
            ta_syntax_node child = at;
            if (!ta_node_field(&child, TA_GRAMMAR_FIELD_expression)) return UINT32_MAX;
            at = child;
            continue;
        }
        break;
    }
    uint32_t offset = ta_node_start(&at);
    for (uint32_t c = 0; c < resolved->call_count; ++c) {
        const ta_resolved_call *call = &resolved->calls[c];
        if (call->reference >= resolved->reference_count) continue;
        if (resolved->references[call->reference].start != offset) continue;
        return ta_spec_return_call_edge(syntax, resolved, c) ? c : UINT32_MAX;
    }
    return UINT32_MAX;
}

static bool ta_spec_result_get(ta_spec_context *context, uint32_t target, ta_spec_result_summary **out);

/* Record one direct return call found by the body walk, without growing the result cache. */
static bool ta_spec_result_record_return(ta_spec_context *context, ta_spec_result_entry *entry,
                                         ta_spec_result_return edge)
{
    for (uint32_t at = 0; at < entry->return_count; ++at)
        if (entry->returns[at].call == edge.call) return true;
    if (entry->return_count == entry->return_capacity) {
        uint32_t capacity = entry->return_capacity ? entry->return_capacity * 2 : 4;
        ta_spec_result_return *returns = ta_allocate(context->program->scratch,
            (size_t)capacity * sizeof *returns, _Alignof(ta_spec_result_return));
        if (returns == NULL) return false;
        if (entry->return_count != 0)
            ta_copy(returns, entry->returns, (size_t)entry->return_count * sizeof *returns);
        entry->returns = returns;
        entry->return_capacity = capacity;
    }
    entry->returns[entry->return_count++] = edge;
    return true;
}

/* Walk the target's body once: every return is either the same record literal of fixed keys or
 * a direct call whose callee summary the worklist resolves later. Return call IDs are recorded
 * here, for both finalization and closure planning. No other source tree is held during the
 * walk, and no result lookup is made. */
static bool ta_spec_result_scan(ta_spec_context *context, ta_spec_result_cache *cache, uint32_t id)
{
    ta_spec_result_entry *entry = &cache->entries[id];
    uint32_t target = entry->definition;
    ta_program *program = context->program;
    ta_compilation *compilation = context->compilation;
    entry->summary = NULL;
    entry->mode = TA_SPEC_RESULT_MODE_NONE;
    entry->count = 0;
    entry->return_count = 0;
    entry->next_return = 0;
    if (target >= program->definitions) return true;
    const ta_function *function = &program->functions[target];
    if (function->specialization != NULL || function->generator || function->async || function->async_generator ||
        function->names_arguments || function->arguments_main || function->script || function->wrapper ||
        function->rebound || function->closure_entry || function->evaluator != 0 || function->declarations_only ||
        !ta_plain_parameters(function) || function->parameter_count > TA_MAX_PARAMETERS ||
        function->text_end <= function->text_start || function->source >= compilation->source_count ||
        function->source >= program->source_capacity) return true;
    ta_source_facts *facts = program->sources[function->source];
    if (facts == NULL || facts->tree_facts == NULL) return true;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    uint32_t own = ta_resolve_function_of(resolved, function->text_start, function->text_end);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].sees_eval) return true;
    /* A private multi-result return carries the literal's lanes past the ordinary result
     * contract checks. A declared scalar or optional scalar contract must reject it, and a
     * declared non-record result (a collection, function, void or an unresolved alias) must
     * stay on the ordinary path; only an unannotated result or a record annotation (whose
     * field contracts are checked at each read) may return lanes. */
    if (function->result_contract != 0 || function->result_optional != 0) return true;
    if (!function->infer_result) {
        const ta_ts_annotation *result = ta_tree_function_result(facts->tree_facts, own, resolved->function_count);
        if (result != NULL ? result->summary == NULL || result->summary->kind != TA_TS_SUMMARY_FIELDS :
            function->result_type != TA_DYNAMIC && function->result_type != 0) return true;
    }
    if (!ta_tree_hold(context->unit, function->source)) return compilation->status == TA_TINYSCRIPT_OK;
    const ta_tree_source *held = ta_tree_held(context->unit);
    ta_source_tree view = {&held->syntax, held->text, held->source, facts};
    ta_syntax_node node;
    if (!ta_node_at(&held->syntax, (ta_node_sought){function->text_start,
            (ta_grammar_symbol)resolved->functions[own].symbol, NULL}, &node)) return true;
    ta_syntax_node body = node;
    if (!ta_node_field(&body, TA_GRAMMAR_FIELD_body) || ta_node_symbol(&body) != TA_GRAMMAR_statement_block) return true;
    ta_syntax_node last;
    if (!ta_spec_last_statement(body, &last) || ta_node_symbol(&last) != TA_GRAMMAR_return_statement) return true;
    ta_bytes names[TA_LITERAL_FIELDS];
    ta_node_walk walk;
    ta_walk_begin(&walk, &body);
    for (bool skip = false; ta_walk_next(&walk, skip);) {
        skip = false;
        ta_grammar_symbol symbol = ta_node_symbol(&walk.node);
        if (symbol == TA_GRAMMAR_try_statement) {
            entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
            return true;
        }
        if (ta_spec_function_boundary(symbol)) {
            skip = true;
            continue;
        }
        if (symbol != TA_GRAMMAR_return_statement) continue;
        ta_syntax_node argument;
        if (!ta_spec_return_argument(walk.node, &argument)) {
            entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
            return true;
        }
        if (ta_node_symbol(&argument) == TA_GRAMMAR_object) {
            if (entry->mode == TA_SPEC_RESULT_MODE_CALL) {
                entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                return true;
            }
            uint32_t keys = 0;
            if (!ta_spec_object_keys(&(ta_spec_object_keys_query){&view, argument, names, &keys}) ||
                keys < 2 || keys > TA_LITERAL_FIELDS) {
                entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                return true;
            }
            if (entry->mode == TA_SPEC_RESULT_MODE_NONE) {
                entry->count = (uint8_t)keys;
                for (uint32_t at = 0; at < keys; ++at) entry->names[at] = names[at];
                entry->mode = TA_SPEC_RESULT_MODE_LITERAL;
            } else {
                if (keys != entry->count) {
                    entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                    return true;
                }
                for (uint32_t at = 0; at < keys; ++at)
                    if (!ta_resolve_same_name(entry->names[at], names[at])) {
                        entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                        return true;
                    }
            }
        } else {
            if (entry->mode == TA_SPEC_RESULT_MODE_LITERAL) {
                entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                return true;
            }
            uint32_t call_index = ta_spec_argument_call(&held->syntax, resolved, argument);
            if (call_index == UINT32_MAX || call_index >= resolved->call_count) {
                entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                return true;
            }
            const ta_resolved_call *call = &resolved->calls[call_index];
            if (call->function != own || call->definition == TA_RESOLVE_NONE ||
                call->definition >= program->definitions) {
                entry->mode = TA_SPEC_RESULT_MODE_DECLINED;
                return true;
            }
            if (!ta_spec_result_record_return(context, entry,
                    (ta_spec_result_return){.call = call_index, .definition = call->definition})) return false;
            entry->mode = TA_SPEC_RESULT_MODE_CALL;
        }
        skip = true;
    }
    return true;
}

/* Sparse per-target result summaries: only targets reached by a direct call are analyzed. */
static bool ta_spec_result_cache_grow(ta_spec_context *context, ta_spec_result_cache *cache)
{
    uint32_t capacity = cache->capacity ? cache->capacity * 2 : 8;
    ta_spec_result_entry *entries = ta_allocate(context->program->scratch,
        (size_t)capacity * sizeof *entries, _Alignof(ta_spec_result_entry));
    uint32_t *order = ta_allocate(context->program->scratch,
        (size_t)capacity * sizeof *order, _Alignof(uint32_t));
    if (entries == NULL || order == NULL) return false;
    if (cache->count != 0) {
        ta_copy(entries, cache->entries, (size_t)cache->count * sizeof *entries);
        ta_copy(order, cache->order, (size_t)cache->count * sizeof *order);
    }
    cache->entries = entries;
    cache->order = order;
    cache->capacity = capacity;
    return true;
}

/* The stable ID of a definition's entry, or UINT32_MAX when it has none yet. */
static uint32_t ta_spec_result_find(const ta_spec_result_cache *cache, uint32_t definition)
{
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[cache->order[middle]].definition < definition) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count && cache->entries[cache->order[low]].definition == definition) return cache->order[low];
    return UINT32_MAX;
}

/* Append an entry: its index is its stable ID, while order holds the sorted ID index. */
static uint32_t ta_spec_result_add(ta_spec_context *context, ta_spec_result_cache *cache, uint32_t definition)
{
    if (cache->count == cache->capacity && !ta_spec_result_cache_grow(context, cache)) return UINT32_MAX;
    uint32_t id = cache->count;
    cache->entries[id] = (ta_spec_result_entry){.definition = definition, .state = TA_SPEC_RESULT_UNSEEN};
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[cache->order[middle]].definition < definition) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count)
        ta_copy(cache->order + low + 1, cache->order + low, (size_t)(cache->count - low) * sizeof *cache->order);
    cache->order[low] = id;
    ++cache->count;
    return id;
}

static bool ta_spec_result_work_push(ta_spec_context *context, ta_spec_result_cache *cache, uint32_t id)
{
    if (cache->work_count == cache->work_capacity) {
        uint32_t capacity = cache->work_capacity ? cache->work_capacity * 2 : 16;
        uint32_t *work = ta_allocate(context->program->scratch,
            (size_t)capacity * sizeof *work, _Alignof(uint32_t));
        if (work == NULL) return false;
        if (cache->work_count != 0) ta_copy(work, cache->work, (size_t)cache->work_count * sizeof *work);
        cache->work = work;
        cache->work_capacity = capacity;
    }
    cache->work[cache->work_count++] = id;
    return true;
}

/* On an allocation failure, clear the active states of the abandoned worklist. */
static void ta_spec_result_abort(ta_spec_result_cache *cache)
{
    for (uint32_t at = 0; at < cache->work_count; ++at) {
        uint32_t id = cache->work[at];
        if (id < cache->count && cache->entries[id].state == TA_SPEC_RESULT_ACTIVE)
            cache->entries[id].state = TA_SPEC_RESULT_UNSEEN;
    }
    cache->work_count = 0;
}

/* Finish a scanned entry once every direct return call's summary is done. */
static bool ta_spec_result_finalize(ta_spec_context *context, ta_spec_result_cache *cache, uint32_t id)
{
    ta_spec_result_entry *entry = &cache->entries[id];
    entry->summary = NULL;
    if (entry->mode != TA_SPEC_RESULT_MODE_LITERAL && entry->mode != TA_SPEC_RESULT_MODE_CALL) return true;
    ta_spec_result_summary local = {.definition = entry->definition};
    if (entry->mode == TA_SPEC_RESULT_MODE_LITERAL) {
        if (entry->count < 2) return true;
        local.count = entry->count;
        for (uint32_t at = 0; at < entry->count; ++at) {
            local.names[at] = entry->names[at];
            local.types[at] = TA_DYNAMIC;
        }
    } else {
        bool found = false;
        for (uint32_t r = 0; r < entry->return_count; ++r) {
            uint32_t callee_id = ta_spec_result_find(cache, entry->returns[r].definition);
            if (callee_id == UINT32_MAX || cache->entries[callee_id].state != TA_SPEC_RESULT_DONE) return true;
            const ta_spec_result_summary *callee = cache->entries[callee_id].summary;
            if (callee == NULL || callee->count < 2 || callee->count > TA_LITERAL_FIELDS) return true;
            if (!found) {
                local.count = callee->count;
                for (uint32_t at = 0; at < callee->count; ++at) {
                    local.names[at] = callee->names[at];
                    local.types[at] = callee->types[at];
                }
                found = true;
            } else {
                if (callee->count != local.count) return true;
                for (uint32_t at = 0; at < callee->count; ++at)
                    if (!ta_resolve_same_name(local.names[at], callee->names[at]) ||
                        local.types[at] != callee->types[at]) return true;
            }
        }
        if (!found) return true;
    }
    ta_spec_result_summary *stored = ta_allocate(context->program->scratch,
        sizeof *stored, _Alignof(ta_spec_result_summary));
    if (stored == NULL) return false;
    *stored = local;
    entry->summary = stored;
    return true;
}

static bool ta_spec_result_get(ta_spec_context *context, uint32_t target, ta_spec_result_summary **out)
{
    *out = NULL;
    ta_spec_result_cache *cache = context->results;
    if (cache == NULL) return false;
    uint32_t root = ta_spec_result_find(cache, target);
    if (root == UINT32_MAX) {
        root = ta_spec_result_add(context, cache, target);
        if (root == UINT32_MAX) return false;
    }
    if (cache->entries[root].state == TA_SPEC_RESULT_DONE) {
        *out = cache->entries[root].summary;
        return true;
    }
    if (cache->entries[root].state == TA_SPEC_RESULT_FAILED) return false;
    cache->work_count = 0;
    if (!ta_spec_result_work_push(context, cache, root)) return false;
    while (cache->work_count != 0) {
        uint32_t id = cache->work[cache->work_count - 1];
        uint8_t state = cache->entries[id].state;
        if (state == TA_SPEC_RESULT_DONE) {
            --cache->work_count;
            continue;
        }
        if (state == TA_SPEC_RESULT_FAILED) {
            ta_spec_result_abort(cache);
            return false;
        }
        if (state == TA_SPEC_RESULT_UNSEEN) {
            cache->entries[id].state = TA_SPEC_RESULT_ACTIVE;
            if (!ta_spec_result_scan(context, cache, id)) {
                cache->entries[id].state = TA_SPEC_RESULT_FAILED;
                ta_spec_result_abort(cache);
                return false;
            }
            continue;
        }
        if (cache->entries[id].mode != TA_SPEC_RESULT_MODE_CALL) {
            if (!ta_spec_result_finalize(context, cache, id)) {
                cache->entries[id].state = TA_SPEC_RESULT_FAILED;
                ta_spec_result_abort(cache);
                return false;
            }
            cache->entries[id].state = TA_SPEC_RESULT_DONE;
            --cache->work_count;
            continue;
        }
        bool pushed = false;
        for (;;) {
            ta_spec_result_entry *entry = &cache->entries[id];
            if (entry->next_return >= entry->return_count) break;
            uint32_t definition = entry->returns[entry->next_return].definition;
            uint32_t dependency = ta_spec_result_find(cache, definition);
            if (dependency == UINT32_MAX) {
                dependency = ta_spec_result_add(context, cache, definition);
                if (dependency == UINT32_MAX) {
                    cache->entries[id].state = TA_SPEC_RESULT_FAILED;
                    ta_spec_result_abort(cache);
                    return false;
                }
            }
            uint8_t dependency_state = cache->entries[dependency].state;
            if (dependency_state == TA_SPEC_RESULT_DONE) {
                cache->entries[id].next_return++;
                continue;
            }
            if (dependency_state == TA_SPEC_RESULT_FAILED) {
                cache->entries[id].state = TA_SPEC_RESULT_FAILED;
                ta_spec_result_abort(cache);
                return false;
            }
            if (dependency_state == TA_SPEC_RESULT_UNSEEN) {
                if (!ta_spec_result_work_push(context, cache, dependency)) {
                    cache->entries[id].state = TA_SPEC_RESULT_FAILED;
                    ta_spec_result_abort(cache);
                    return false;
                }
                pushed = true;
                break;
            }
            /* An active dependency closes a return-call cycle: neither side has a finite
             * summary to forward, so this entry declines and the cycle unwinds. */
            cache->entries[id].mode = TA_SPEC_RESULT_MODE_DECLINED;
            cache->entries[id].next_return = cache->entries[id].return_count;
            break;
        }
        if (pushed) continue;
        if (!ta_spec_result_finalize(context, cache, id)) {
            cache->entries[id].state = TA_SPEC_RESULT_FAILED;
            ta_spec_result_abort(cache);
            return false;
        }
        cache->entries[id].state = TA_SPEC_RESULT_DONE;
        --cache->work_count;
    }
    *out = cache->entries[root].summary;
    return true;
}

/* The direct return call IDs recorded for a definition, or NULL when none were analyzed. */
static const ta_spec_result_return *ta_spec_result_returns(const ta_spec_context *context,
                                                           uint32_t definition, uint32_t *count)
{
    *count = 0;
    const ta_spec_result_cache *cache = context->results;
    if (cache == NULL) return NULL;
    uint32_t id = ta_spec_result_find(cache, definition);
    if (id == UINT32_MAX) return NULL;
    *count = cache->entries[id].return_count;
    return cache->entries[id].returns;
}

static bool ta_spec_result_is_return_call(const ta_spec_context *context, uint32_t definition, uint32_t call)
{
    uint32_t count = 0;
    const ta_spec_result_return *returns = ta_spec_result_returns(context, definition, &count);
    for (uint32_t at = 0; at < count; ++at)
        if (returns[at].call == call) return true;
    return false;
}

/* Interns the result keys into the image's string table and one shared field layout. */
static bool ta_spec_result_layout(ta_spec_context *context, ta_spec_result_summary *summary, uint32_t target)
{
    if (summary == NULL || summary->count < 2) return false;
    if (summary->layout != NULL) return true;
    ta_program *program = context->program;
    if (target >= program->definitions) return false;
    const ta_function *function = &program->functions[target];
    if (function->source >= program->source_capacity) return false;
    const ta_source_facts *facts = program->sources[function->source];
    if (facts == NULL) return false;
    ta_place place = {context->compilation, facts, function->source, 0};
    ta_body literals = {.program = program};
    uint32_t references[TA_LITERAL_FIELDS];
    for (uint32_t at = 0; at < summary->count; ++at)
        if (!ta_intern_string((ta_emitter){&place, &literals},
                (ta_string_request){.literal = (ta_literal){.kind = TA_WORD, .text = summary->names[at]}},
                &references[at])) return false;
    uint32_t hash = 2166136261u;
    for (uint32_t at = 0; at < summary->count; ++at) {
        hash = (hash ^ (uint32_t)summary->names[at].length) * 16777619u;
        for (size_t unit = 0; unit < summary->names[at].length; ++unit)
            hash = (hash ^ summary->names[at].data[unit]) * 16777619u;
    }
    const ta_image_layout **bucket = &program->layout_buckets[hash % 64];
    ta_bytes data = {program->data.data, program->data.length};
    for (const ta_image_layout *layout = *bucket; layout != NULL; layout = layout->bucket_next) {
        if (layout->hash != hash || layout->count != summary->count) continue;
        uint32_t field = 0;
        for (; field < summary->count; ++field) {
            if (layout->names[field] == references[field]) continue;
            uint8_t storage[256];
            ta_buffer decoded = {storage, sizeof storage, 0};
            ta_bytes previous;
            if (!ta_identifier_string(summary->names[field], &decoded) ||
                !ta_literal_utf16_at(data, layout->names[field], &previous) ||
                !ta_equal(previous, (ta_bytes){decoded.data, decoded.length})) break;
        }
        if (field == summary->count) {
            summary->layout = layout;
            return true;
        }
    }
    size_t bytes = summary->count * sizeof *references;
    ta_image_layout *layout = ta_allocate(program->scratch, sizeof *layout + bytes, _Alignof(ta_image_layout));
    if (layout == NULL) return false;
    layout->previous = program->layouts;
    layout->index = layout->previous ? layout->previous->index + 1 : 0;
    layout->hash = hash;
    layout->bucket_next = *bucket;
    layout->count = summary->count;
    ta_copy(layout->names, references, bytes);
    *bucket = layout;
    program->layouts = layout;
    summary->layout = layout;
    return true;
}

/* The binding-use index of the query's source, built on first use. */
static bool ta_spec_binding_index_get(const ta_spec_binding_query *query, const ta_spec_binding_index **out)
{
    ta_spec_context *context = query->context;
    const ta_resolved_source *resolved = query->resolved;
    uint32_t source = query->source;
    if (resolved == NULL || source >= context->compilation->source_count) return false;
    if (context->binding_indexes == NULL) {
        context->binding_indexes = ta_allocate(context->program->scratch,
            (size_t)context->compilation->source_count * sizeof *context->binding_indexes,
            _Alignof(ta_spec_binding_index));
        if (context->binding_indexes == NULL) return false;
        ta_zero(context->binding_indexes,
            (size_t)context->compilation->source_count * sizeof *context->binding_indexes);
    }
    ta_spec_binding_index *index = &context->binding_indexes[source];
    if (index->resolved == NULL) {
        uint32_t bindings = resolved->binding_count;
        uint32_t references = resolved->reference_count;
        uint32_t *first = ta_allocate(context->program->scratch,
            ((size_t)bindings + 1) * sizeof *first, _Alignof(uint32_t));
        uint32_t *indices = ta_allocate(context->program->scratch,
            ((size_t)references + 1) * sizeof *indices, _Alignof(uint32_t));
        if (first == NULL || indices == NULL) return false;
        ta_zero(first, ((size_t)bindings + 1) * sizeof *first);
        for (uint32_t r = 0; r < references; ++r) {
            uint32_t binding = resolved->references[r].binding;
            if (binding < bindings) ++first[binding + 1];
        }
        for (uint32_t b = 0; b < bindings; ++b) first[b + 1] += first[b];
        uint32_t bound = first[bindings];
        /* Fill from the end so first[b + 1] walks back to the start of b, then shift the starts
         * left and put the bound count at the end. */
        for (uint32_t r = references; r != 0; --r) {
            uint32_t binding = resolved->references[r - 1].binding;
            if (binding < bindings) indices[--first[binding + 1]] = r - 1;
        }
        for (uint32_t b = 0; b < bindings; ++b) first[b] = first[b + 1];
        first[bindings] = bound;
        index->resolved = resolved;
        index->first = first;
        index->references = indices;
    }
    if (index->resolved != resolved) return false;
    *out = index;
    return true;
}

static ta_spec_binding_uses ta_spec_binding_index_uses(const ta_spec_binding_index *index, uint32_t binding)
{
    if (binding >= index->resolved->binding_count) return (ta_spec_binding_uses){0};
    uint32_t first = index->first[binding], end = index->first[binding + 1];
    return (ta_spec_binding_uses){.indices = index->references + first, .count = end - first};
}

/* The source range of the statement list (or classic for statement) a variable declarator is a
 * direct statement of, where its declaration runs before every use inside it; false when it is
 * nested in a branch, loop body or other statement that may not run. */
static bool ta_spec_alias_owner(const ta_syntax *syntax, ta_syntax_node declarator, ta_syntax_node *out)
{
    ta_spec_parent declaration, scope;
    if (!ta_spec_parent_node(syntax, declarator, &declaration)) return false;
    ta_grammar_symbol symbol = ta_node_symbol(&declaration.parent);
    if (symbol != TA_GRAMMAR_variable_declaration && symbol != TA_GRAMMAR_variable_declaration_noterm &&
        symbol != TA_GRAMMAR_lexical_declaration && symbol != TA_GRAMMAR_lexical_declaration_noterm) return false;
    if (!ta_spec_parent_node(syntax, declaration.parent, &scope)) return false;
    ta_syntax_node owner = scope.parent;
    ta_grammar_symbol owner_symbol = ta_node_symbol(&owner);
    if (owner_symbol != TA_GRAMMAR_statement_block && owner_symbol != TA_GRAMMAR_program &&
        owner_symbol != TA_GRAMMAR_switch_case && owner_symbol != TA_GRAMMAR_switch_default) {
        if (owner_symbol != TA_GRAMMAR_for_classic) return false;
        ta_spec_parent loop;
        if (!ta_spec_parent_node(syntax, owner, &loop) || ta_node_symbol(&loop.parent) != TA_GRAMMAR_for_statement)
            return false;
        owner = loop.parent;
    }
    *out = owner;
    return true;
}

/* The consumer of a multi-result call: a plain member read after the call, a local variable
 * holding the call whose every use is a plain member read of a result field, or a variable
 * declaration's object pattern whose fixed keys all name result fields. */
static bool ta_spec_result_consumer(const ta_spec_consumer_request *request)
{
    ta_spec_context *context = request->context;
    if (!ta_tree_hold(context->unit, request->source)) return false;
    const ta_tree_source *held = ta_tree_held(context->unit);
    ta_source_tree view = {&held->syntax, held->text, held->source, NULL};
    uint32_t offset = request->resolved->references[request->edge->reference].start;
    ta_syntax_node chain;
    if (!ta_spec_chain_at(&held->syntax, offset, &chain)) return false;
    ta_syntax_node tail;
    if (!ta_spec_call_tail(chain, &tail)) return false;
    ta_syntax_node after = tail;
    bool has_after = false;
    while (ta_node_next(&after)) {
        if (ta_trivia_symbol(ta_node_symbol(&after))) continue;
        has_after = true;
        break;
    }
    if (has_after) {
        if (ta_node_symbol(&after) != TA_GRAMMAR_call_tail) return false;
        ta_syntax_node opening = after;
        if (!ta_node_first(&opening) || ta_node_symbol(&opening) != TA_GRAMMAR_TOKEN_DOT) return false;
        ta_syntax_node property = after;
        if (!ta_node_field(&property, TA_GRAMMAR_FIELD_property) ||
            ta_node_symbol(&property) != TA_GRAMMAR_identifier_name) return false;
        ta_syntax_node more = after;
        while (ta_node_next(&more)) {
            if (ta_trivia_symbol(ta_node_symbol(&more))) continue;
            if (ta_node_symbol(&more) == TA_GRAMMAR_call_tail) return false;
        }
        if (!ta_spec_chain_context_read(&held->syntax, chain)) return false;
        uint32_t ordinal = 0;
        if (!ta_spec_result_name(request->summary, ta_node_text(&view, &property), &ordinal)) return false;
        request->consumer->consumer = TA_SPECIALIZATION_CONSUMER_MEMBER_READ;
        request->consumer->consumed = 1;
        request->consumer->fields[0] = (uint8_t)ordinal;
        request->consumer->member = ordinal;
        return true;
    }
    ta_spec_parent parent;
    if (!ta_spec_parent_node(&held->syntax, chain, &parent) ||
        ta_node_symbol(&parent.parent) != TA_GRAMMAR_variable_declarator ||
        parent.field != TA_GRAMMAR_FIELD_value) return false;
    ta_syntax_node name = parent.parent;
    if (!ta_node_field(&name, TA_GRAMMAR_FIELD_name)) return false;
    if (ta_node_symbol(&name) == TA_GRAMMAR_binding_target) {
        if (!ta_node_first(&name)) return false;
    }
    if (ta_node_symbol(&name) == TA_GRAMMAR_object_pattern) {
        uint32_t consumed = 0;
        ta_syntax_node member = name;
        if (!ta_node_first(&member)) return false;
        do {
            ta_grammar_symbol symbol = ta_node_symbol(&member);
            if (ta_spec_skip_object_symbol(symbol)) continue;
            if (symbol != TA_GRAMMAR_pattern_property && symbol != TA_GRAMMAR_object_member) return false;
            ta_syntax_node key = member;
            ta_syntax_node first = member;
            ta_bytes key_name = {0};
            if (!ta_node_first(&first)) return false;
            if (ta_node_symbol(&first) == TA_GRAMMAR_identifier) {
                key_name = ta_node_text(&view, &first);
            } else {
                if (!ta_node_field(&key, TA_GRAMMAR_FIELD_key)) return false;
                if (ta_node_symbol(&key) == TA_GRAMMAR_property_key && !ta_node_first(&key)) return false;
                if (ta_node_symbol(&key) != TA_GRAMMAR_identifier_name) return false;
                key_name = ta_node_text(&view, &key);
            }
            uint32_t ordinal = 0;
            if (consumed == TA_LITERAL_FIELDS || !ta_spec_result_name(request->summary, key_name, &ordinal)) return false;
            request->consumer->fields[consumed++] = (uint8_t)ordinal;
        } while (ta_node_next(&member));
        if (consumed == 0) return false;
        request->consumer->consumer = TA_SPECIALIZATION_CONSUMER_DESTRUCTURE;
        request->consumer->consumed = (uint8_t)consumed;
        return true;
    }
    if (ta_node_symbol(&name) != TA_GRAMMAR_identifier) return false;
    uint32_t binding = ta_resolve_find((ta_resolve_table){request->resolved->bindings,
        request->resolved->binding_count, sizeof *request->resolved->bindings}, ta_node_start(&name));
    if (binding == TA_RESOLVE_NONE || binding >= request->resolved->binding_count) return false;
    const ta_resolved_binding *entry = &request->resolved->bindings[binding];
    if ((entry->kind != TA_BIND_CONST && entry->kind != TA_BIND_LET && entry->kind != TA_BIND_VAR) ||
        entry->pattern || entry->for_head || entry->captured || entry->assigned || entry->redeclared ||
        entry->exported || entry->enumeration) return false;
    if (request->edge->function == TA_RESOLVE_NONE ||
        ta_resolve_function_before(request->resolved, entry->start) != request->edge->function) return false;
    ta_syntax_node owner;
    if (entry->initializer_end == 0 || !ta_spec_alias_owner(&held->syntax, parent.parent, &owner)) return false;
    uint32_t owner_start = ta_node_start(&owner), owner_end = ta_node_end(&owner);
    if (entry->start < owner_start || entry->initializer_end > owner_end) return false;
    const ta_spec_binding_index *binding_index = NULL;
    if (!ta_spec_binding_index_get(&(ta_spec_binding_query){.context = context, .resolved = request->resolved,
            .source = request->source}, &binding_index)) return false;
    ta_spec_binding_uses uses = ta_spec_binding_index_uses(binding_index, binding);
    uint32_t consumed = 0;
    bool used = false;
    for (uint32_t use_at = 0; use_at < uses.count; ++use_at) {
        const ta_resolved_reference *reference = &request->resolved->references[uses.indices[use_at]];
        if (reference->function != request->edge->function || !reference->after_initializer ||
            reference->start < entry->initializer_end || reference->start < owner_start ||
            reference->start >= owner_end) return false;
        uint32_t ordinal = 0;
        if (!ta_spec_member_read(&(ta_spec_member_query){&held->syntax, &view, reference->start,
                request->summary, &ordinal})) return false;
        bool seen = false;
        for (uint32_t at = 0; at < consumed; ++at)
            if (request->consumer->fields[at] == ordinal) seen = true;
        if (!seen) {
            if (consumed == TA_LITERAL_FIELDS) return false;
            request->consumer->fields[consumed++] = (uint8_t)ordinal;
        }
        used = true;
    }
    if (!used) return false;
    request->consumer->consumer = TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ;
    request->consumer->consumed = (uint8_t)consumed;
    request->consumer->member = request->consumer->fields[0];
    return true;
}

/* Whether a resolved call's result is returned directly by a return statement of its function:
 * the call's chain is the whole return argument, with no property read or other use after it. */
static bool ta_spec_return_call_edge(const ta_syntax *syntax, const ta_resolved_source *resolved,
    uint32_t call_index)
{
    if (call_index >= resolved->call_count) return false;
    const ta_resolved_call *call = &resolved->calls[call_index];
    if (call->reference >= resolved->reference_count || call->construct || call->optional || call->tagged ||
        call->direct_eval || call->spread) return false;
    uint32_t offset = resolved->references[call->reference].start;
    ta_syntax_node chain;
    if (!ta_spec_chain_at(syntax, offset, &chain)) return false;
    ta_syntax_node tail;
    if (!ta_spec_call_tail(chain, &tail)) return false;
    ta_syntax_node after = tail;
    while (ta_node_next(&after))
        if (!ta_trivia_symbol(ta_node_symbol(&after))) return false;
    ta_syntax_node current = chain;
    for (;;) {
        ta_spec_parent parent;
        if (!ta_spec_parent_node(syntax, current, &parent)) return false;
        ta_grammar_symbol symbol = ta_node_symbol(&parent.parent);
        if (symbol == TA_GRAMMAR_parenthesized_expression || symbol == TA_GRAMMAR_type_assertion) {
            current = parent.parent;
            continue;
        }
        return symbol == TA_GRAMMAR_return_statement;
    }
}

/* A call whose result a result-shape function returns directly: every lane is returned in field
 * order, so the call's consumer is the enclosing return. */
static bool ta_spec_result_return_consumer(const ta_spec_consumer_request *request)
{
    if (request->edge->function == TA_RESOLVE_NONE || request->edge->function >= request->resolved->function_count)
        return false;
    uint32_t definition = request->resolved->functions[request->edge->function].definition;
    if (definition == TA_RESOLVE_NONE || definition >= request->context->program->definitions) return false;
    uint32_t call_index = (uint32_t)(request->edge - request->resolved->calls);
    ta_spec_result_summary *caller = NULL;
    if (!ta_spec_result_get(request->context, definition, &caller)) return false;
    if (caller == NULL || caller->count != request->summary->count) return false;
    if (!ta_spec_result_is_return_call(request->context, definition, call_index)) return false;
    for (uint32_t at = 0; at < caller->count; ++at)
        if (!ta_resolve_same_name(caller->names[at], request->summary->names[at]) ||
            caller->types[at] != request->summary->types[at]) return false;
    request->consumer->consumer = TA_SPECIALIZATION_CONSUMER_RETURN;
    request->consumer->consumed = request->summary->count;
    request->consumer->member = 0;
    for (uint32_t at = 0; at < request->summary->count; ++at)
        request->consumer->fields[at] = (uint8_t)at;
    return true;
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
        !ta_plain_parameters(function) || function->parameter_count == 0 ||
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
    const ta_spec_binding_index *binding_index = NULL;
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
        if (binding_index == NULL && !ta_spec_binding_index_get(&(ta_spec_binding_query){.context = context,
                .resolved = resolved, .source = function->source}, &binding_index)) return false;
        bool valid = true, needs_present = false, used = false;
        uint32_t fields_used = 0;
        ta_spec_binding_uses uses = ta_spec_binding_index_uses(binding_index, binding);
        for (uint32_t use_at = 0; use_at < uses.count && valid; ++use_at) {
            const ta_resolved_reference *reference = &resolved->references[uses.indices[use_at]];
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
        summary->optional[p] = optional;
        summary->needs_present[p] = needs_present;
        summary->used[p] = fields_used;
        any = true;
    }
    if (!any) for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) summary->shapes[p] = NULL;
    return true;
}

/* Sparse per-target summaries: only targets reached by a direct call are analyzed, and only a
 * target with a record split allocates a summary. Entries stay sorted by definition. */
static bool ta_spec_summary_cache_grow(ta_spec_context *context, ta_spec_summary_cache *cache)
{
    uint32_t capacity = cache->capacity ? cache->capacity * 2 : 8;
    ta_spec_summary_entry *entries = ta_allocate(context->program->scratch,
        (size_t)capacity * sizeof *entries, _Alignof(ta_spec_summary_entry));
    if (entries == NULL) return false;
    if (cache->count != 0) ta_copy(entries, cache->entries, (size_t)cache->count * sizeof *entries);
    cache->entries = entries;
    cache->capacity = capacity;
    return true;
}

static bool ta_spec_summary_get(ta_spec_context *context, ta_spec_summary_cache *cache, ta_spec_summary_query *query)
{
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[middle].definition < query->target) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count && cache->entries[low].definition == query->target) {
        query->summary = cache->entries[low].summary;
        return true;
    }
    ta_spec_record_summary local = {0};
    if (!ta_spec_analyze_target(context, query->target, &local)) return false;
    bool split = false;
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS && !split; ++p) split = local.shapes[p] != NULL;
    const ta_spec_record_summary *stored = NULL;
    if (split) {
        ta_spec_record_summary *copy = ta_allocate(context->program->scratch, sizeof *copy,
            _Alignof(ta_spec_record_summary));
        if (copy == NULL) return false;
        *copy = local;
        stored = copy;
    }
    if (cache->count == cache->capacity && !ta_spec_summary_cache_grow(context, cache)) return false;
    if (low < cache->count)
        ta_copy(cache->entries + low + 1, cache->entries + low, (size_t)(cache->count - low) * sizeof *cache->entries);
    cache->entries[low] = (ta_spec_summary_entry){.definition = query->target, .summary = stored};
    ++cache->count;
    query->summary = stored;
    return true;
}

/* Record summaries with forwarding: a parameter's references may be field reads or direct calls
 * forwarding the whole parameter to a consumer parameter with a compatible split shape. All
 * targets reached by direct calls are analyzed together, so unannotated wrappers adopt a
 * consumer shape and forwarding chains and cycles converge before plans are built. */
static bool ta_spec_edge_read(const ta_spec_edge_request *request, ta_spec_call_edge *out);

enum { TA_SPEC_REF_READ = 1, TA_SPEC_REF_FORWARD = 2 };

typedef struct {
    uint8_t kind;
    ta_bytes field; /* READ: field name. */
    bool optional_read; /* READ: ?. */
    uint32_t call, argument, target, target_parameter; /* FORWARD */
} ta_spec_ref_info;

typedef struct {
    uint32_t binding;
    const ta_ts_summary *annotation_shape;
    bool annotation_optional;
    bool dead, optional, needs_present, split;
    const ta_ts_summary *shape;
    uint32_t used;
    ta_spec_ref_info *refs;
    uint32_t ref_count, ref_capacity;
} ta_spec_param_analysis;

typedef struct {
    uint32_t definition, own, cost;
    const ta_function *function;
    const ta_resolved_source *resolved;
    uint32_t parameter_count;
    bool eligible;
    ta_spec_param_analysis *params;
} ta_spec_target_analysis;

typedef struct {
    const ta_program *program;
    const ta_spec_target_analysis *wrapper;
    const ta_spec_ref_info *ref;
    const ta_spec_target_analysis *consumer;
} ta_spec_forward_query;

static uint32_t ta_spec_analysis_index(const ta_spec_summary_cache *cache, uint32_t target)
{
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[middle].definition < target) low = middle + 1;
        else high = middle;
    }
    return low < cache->count && cache->entries[low].definition == target ? low : UINT32_MAX;
}

static bool ta_spec_summary_reserve(ta_spec_context *context, ta_spec_summary_cache *cache, uint32_t target)
{
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[middle].definition < target) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count && cache->entries[low].definition == target) return true;
    if (cache->count == cache->capacity && !ta_spec_summary_cache_grow(context, cache)) return false;
    if (low < cache->count)
        ta_copy(cache->entries + low + 1, cache->entries + low, (size_t)(cache->count - low) * sizeof *cache->entries);
    cache->entries[low] = (ta_spec_summary_entry){.definition = target, .summary = NULL};
    ++cache->count;
    return true;
}

static bool ta_spec_ref_add(ta_spec_context *context, ta_spec_param_analysis *param, ta_spec_ref_info info)
{
    if (param->ref_count == param->ref_capacity) {
        uint32_t capacity = param->ref_capacity ? param->ref_capacity * 2 : 4;
        ta_spec_ref_info *refs = ta_allocate(context->program->scratch,
            (size_t)capacity * sizeof *refs, _Alignof(ta_spec_ref_info));
        if (refs == NULL) return false;
        if (param->ref_count != 0) ta_copy(refs, param->refs, (size_t)param->ref_count * sizeof *refs);
        param->refs = refs;
        param->ref_capacity = capacity;
    }
    param->refs[param->ref_count++] = info;
    return true;
}

/* The wrapper parameter bound by a call's direct bare identifier argument, or UINT32_MAX. */
static uint32_t ta_spec_call_argument_parameter(const ta_spec_target_analysis *state, uint32_t call, uint32_t argument)
{
    const ta_resolved_source *resolved = state->resolved;
    for (uint32_t r = 0; r < resolved->reference_count; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->function != state->own || reference->call != call || reference->argument != argument) continue;
        for (uint32_t p = 0; p < state->parameter_count; ++p)
            if (state->params[p].binding == reference->binding) return p;
        return UINT32_MAX;
    }
    return UINT32_MAX;
}

/* A forwarding call must specialize every other argument too: no other split record parameter,
 * and each plain argument must pass the consumer's parameter contract without fallback. */
static bool ta_spec_forward_call_safe(ta_spec_forward_query query)
{
    const ta_spec_target_analysis *wrapper = query.wrapper, *consumer = query.consumer;
    const ta_spec_ref_info *ref = query.ref;
    const ta_resolved_call *edge = &wrapper->resolved->calls[ref->call];
    const ta_function *target = &query.program->functions[ref->target];
    if (edge->argument_count > target->parameter_count) return false;
    for (uint32_t q = 0; q < target->parameter_count; ++q) {
        if (q == ref->argument) continue;
        const ta_spec_param_analysis *other = q < consumer->parameter_count ? &consumer->params[q] : NULL;
        bool other_splits = other != NULL && other->split;
        if (q < edge->argument_count) {
            if (other_splits) return false;
            uint8_t want = target->parameter_types[q];
            uint32_t argument_parameter = ta_spec_call_argument_parameter(wrapper, ref->call, q);
            if (argument_parameter != UINT32_MAX) {
                if (wrapper->params[argument_parameter].split) return false;
                uint8_t got = wrapper->function->parameter_types[argument_parameter];
                if (want == TA_DYNAMIC || got == want) continue;
                if ((want == TA_NUMBER || want == TA_BOOLEAN || want == TA_STRING) && got == TA_DYNAMIC &&
                    (q >= 32u || (target->inferred_parameters & (1u << q)) == 0)) continue;
                return false;
            }
            if (want != TA_DYNAMIC) return false;
        } else if (other_splits) {
            if (other == NULL || !other->optional || other->needs_present) return false;
        } else {
            uint8_t want = target->parameter_types[q];
            if (want == TA_DYNAMIC) continue;
            if (want != TA_NUMBER && want != TA_BOOLEAN && want != TA_STRING) return false;
            if (q < 32u && (target->inferred_parameters & (1u << q)) != 0) return false;
        }
    }
    return true;
}

static bool ta_spec_analyze_structure(ta_spec_context *context, uint32_t target, ta_spec_target_analysis *state)
{
    ta_program *program = context->program;
    ta_compilation *compilation = context->compilation;
    state->definition = target;
    if (target >= program->definitions) return true;
    const ta_function *function = &program->functions[target];
    if (function->specialization != NULL || function->generator || function->async || function->names_arguments ||
        !ta_plain_parameters(function) || function->parameter_count == 0 ||
        function->parameter_count > TA_MAX_PARAMETERS || function->source >= compilation->source_count ||
        function->source >= program->source_capacity) return true;
    ta_source_facts *facts = program->sources[function->source];
    if (facts == NULL || facts->tree_facts == NULL) return true;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
        sizeof *resolved->functions}, function->text_start);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].sees_eval) return true;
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
    ta_spec_param_analysis *params = ta_allocate(program->scratch,
        (size_t)function->parameter_count * sizeof *params, _Alignof(ta_spec_param_analysis));
    if (params == NULL) return false;
    ta_zero(params, (size_t)function->parameter_count * sizeof *params);
    state->function = function;
    state->resolved = resolved;
    state->own = own;
    state->cost = ta_spec_body_cost(resolved, own);
    state->parameter_count = function->parameter_count;
    state->params = params;
    state->eligible = true;
    const ta_spec_binding_index *binding_index = NULL;
    if (!ta_spec_binding_index_get(&(ta_spec_binding_query){.context = context, .resolved = resolved,
            .source = function->source}, &binding_index)) return false;
    for (uint32_t p = 0; p < function->parameter_count; ++p) {
        ta_spec_param_analysis *param = &params[p];
        param->binding = relations->parameters[relations->parameter_first[own] + p];
        if (param->binding == TA_RESOLVE_NONE || param->binding >= resolved->binding_count) {
            param->dead = true;
            continue;
        }
        const ta_resolved_binding *entry = &resolved->bindings[param->binding];
        if (entry->kind != TA_BIND_PARAMETER || entry->captured || entry->assigned || entry->redeclared) {
            param->dead = true;
            continue;
        }
        ta_hint_node_query query = {&held->syntax, resolved, facts, held->text, &ast.parameters[p].storage};
        bool optional = false;
        const ta_ts_summary *shape = ta_hint_parameter_record_summary(&query, program->scratch, &optional);
        if (shape != NULL && (shape->kind != TA_TS_SUMMARY_FIELDS || shape->count == 0 || shape->count > TA_LITERAL_FIELDS)) {
            param->dead = true;
            continue;
        }
        param->annotation_shape = shape;
        param->annotation_optional = shape != NULL && optional;
        param->shape = shape;
        param->optional = param->annotation_optional;
        ta_spec_binding_uses uses = ta_spec_binding_index_uses(binding_index, param->binding);
        for (uint32_t use_at = 0; use_at < uses.count; ++use_at) {
            const ta_resolved_reference *reference = &resolved->references[uses.indices[use_at]];
            if (reference->function != own) {
                param->dead = true;
                break;
            }
            ta_spec_ref_info info = {0};
            if (reference->call != TA_RESOLVE_NONE) {
                ta_spec_call_edge call_edge;
                if (!ta_spec_edge_read(&(ta_spec_edge_request){program, resolved, function->source, reference->call},
                        &call_edge) || call_edge.call->function != own ||
                    reference->argument >= call_edge.call->argument_count ||
                    call_edge.call->definition >= program->definitions) {
                    param->dead = true;
                    break;
                }
                const ta_function *callee = &program->functions[call_edge.call->definition];
                if (callee->parameter_count == 0 || callee->parameter_count > TA_MAX_PARAMETERS ||
                    reference->argument >= callee->parameter_count ||
                    call_edge.call->argument_count > callee->parameter_count) {
                    param->dead = true;
                    break;
                }
                info.kind = TA_SPEC_REF_FORWARD;
                info.call = reference->call;
                info.argument = reference->argument;
                info.target = call_edge.call->definition;
                info.target_parameter = reference->argument;
            } else {
                ta_spec_use_query use = {&ast.view, &ast.function, NULL, reference->start, false};
                ta_bytes name;
                bool optional_read;
                if (!ta_spec_use_read_name(&use, &name, &optional_read)) {
                    param->dead = true;
                    break;
                }
                info.kind = TA_SPEC_REF_READ;
                info.field = name;
                info.optional_read = optional_read;
            }
            if (!ta_spec_ref_add(context, param, info)) return false;
        }
    }
    return true;
}

/* Propagate shapes, dead parameters, used fields and needs-present facts to a fixed point. Every
 * field only grows (shape set once, dead set once, used bits OR in, needs-present set once), so
 * the loop terminates without an arbitrary round limit. */
static void ta_spec_analysis_propagate(const ta_spec_summary_cache *cache, ta_spec_target_analysis *states)
{
    for (;;) {
        bool changed = false;
        for (uint32_t index = 0; index < cache->count; ++index) {
            ta_spec_target_analysis *state = &states[index];
            if (!state->eligible) continue;
            for (uint32_t p = 0; p < state->parameter_count; ++p) {
                ta_spec_param_analysis *param = &state->params[p];
                if (param->dead) continue;
                if (param->annotation_shape == NULL) {
                    const ta_ts_summary *adopt = NULL;
                    bool any = false, wait = false, dead = false;
                    for (uint32_t r = 0; r < param->ref_count && !dead; ++r) {
                        const ta_spec_ref_info *ref = &param->refs[r];
                        if (ref->kind != TA_SPEC_REF_FORWARD) continue;
                        any = true;
                        uint32_t ci = ta_spec_analysis_index(cache, ref->target);
                        if (ci == UINT32_MAX || !states[ci].eligible ||
                            ref->target_parameter >= states[ci].parameter_count) {
                            dead = true;
                            break;
                        }
                        const ta_spec_param_analysis *consumer = &states[ci].params[ref->target_parameter];
                        if (consumer->dead) {
                            dead = true;
                            break;
                        }
                        if (consumer->shape == NULL) {
                            wait = true;
                            continue;
                        }
                        if (adopt == NULL) adopt = consumer->shape;
                        else if (!ta_spec_shape_equal(adopt, consumer->shape)) {
                            dead = true;
                            break;
                        }
                    }
                    if (dead) {
                        param->dead = true;
                        changed = true;
                        continue;
                    }
                    if (any && !wait && adopt != NULL && param->shape == NULL) {
                        param->shape = adopt;
                        param->optional = false;
                        changed = true;
                    }
                }
                if (param->shape == NULL) continue;
                uint32_t own_used = 0;
                bool own_needs = false, valid = true;
                for (uint32_t r = 0; r < param->ref_count; ++r) {
                    const ta_spec_ref_info *ref = &param->refs[r];
                    if (ref->kind != TA_SPEC_REF_READ) continue;
                    uint32_t field = UINT32_MAX;
                    for (uint32_t f = 0; f < param->shape->count; ++f)
                        if (ta_resolve_same_name(param->shape->fields[f].name, ref->field)) {
                            field = f;
                            break;
                        }
                    if (field == UINT32_MAX) {
                        valid = false;
                        break;
                    }
                    if (param->optional && !ref->optional_read) own_needs = true;
                    own_used |= 1u << field;
                }
                if (!valid) {
                    param->dead = true;
                    changed = true;
                    continue;
                }
                uint32_t used = own_used;
                bool needs = own_needs;
                for (uint32_t r = 0; r < param->ref_count; ++r) {
                    const ta_spec_ref_info *ref = &param->refs[r];
                    if (ref->kind != TA_SPEC_REF_FORWARD) continue;
                    uint32_t ci = ta_spec_analysis_index(cache, ref->target);
                    if (ci == UINT32_MAX || !states[ci].eligible ||
                        ref->target_parameter >= states[ci].parameter_count) {
                        param->dead = true;
                        changed = true;
                        break;
                    }
                    const ta_spec_param_analysis *consumer = &states[ci].params[ref->target_parameter];
                    if (consumer->dead) {
                        param->dead = true;
                        changed = true;
                        break;
                    }
                    if (consumer->shape != NULL && !ta_spec_shape_equal(param->shape, consumer->shape)) {
                        param->dead = true;
                        changed = true;
                        break;
                    }
                    if (consumer->shape == NULL) continue;
                    used |= consumer->used;
                    if (param->optional && (!consumer->optional || consumer->needs_present)) needs = true;
                }
                if (param->dead) continue;
                uint32_t merged = param->used | used;
                if (merged != param->used) {
                    param->used = merged;
                    changed = true;
                }
                if (needs && !param->needs_present) {
                    param->needs_present = true;
                    changed = true;
                }
            }
        }
        if (!changed) return;
    }
}

/* Clear split candidates until every forwarding consumer also splits and every other argument
 * can pass specialization. Starting from the used-shape candidates is the greatest fixed point,
 * so a cycle with a field-use seed keeps splitting while a seedless cycle clears. Split only
 * clears, so the loop terminates without an arbitrary round limit. */
static void ta_spec_analysis_select(ta_spec_context *context, const ta_spec_summary_cache *cache,
    ta_spec_target_analysis *states)
{
    for (uint32_t index = 0; index < cache->count; ++index) {
        ta_spec_target_analysis *state = &states[index];
        if (!state->eligible) continue;
        for (uint32_t p = 0; p < state->parameter_count; ++p) {
            ta_spec_param_analysis *param = &state->params[p];
            param->split = !param->dead && param->shape != NULL && param->used != 0;
        }
    }
    for (;;) {
        bool changed = false;
        for (uint32_t index = 0; index < cache->count; ++index) {
            ta_spec_target_analysis *state = &states[index];
            if (!state->eligible) continue;
            for (uint32_t p = 0; p < state->parameter_count; ++p) {
                ta_spec_param_analysis *param = &state->params[p];
                if (!param->split) continue;
                for (uint32_t r = 0; r < param->ref_count; ++r) {
                    const ta_spec_ref_info *ref = &param->refs[r];
                    if (ref->kind != TA_SPEC_REF_FORWARD) continue;
                    uint32_t ci = ta_spec_analysis_index(cache, ref->target);
                    if (ci == UINT32_MAX || !states[ci].eligible ||
                        ref->target_parameter >= states[ci].parameter_count ||
                        !states[ci].params[ref->target_parameter].split ||
                        !ta_spec_forward_call_safe((ta_spec_forward_query){context->program, state, ref, &states[ci]})) {
                        param->split = false;
                        changed = true;
                        break;
                    }
                }
            }
        }
        if (!changed) return;
    }
}

static bool ta_spec_analyze_summaries(ta_spec_context *context, ta_spec_summary_cache *cache)
{
    ta_program *program = context->program;
    ta_compilation *compilation = context->compilation;
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_source_facts *facts = s < program->source_capacity ? program->sources[s] : NULL;
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t c = 0; c < resolved->call_count; ++c) {
            ta_spec_call_edge edge;
            if (!ta_spec_edge_read(&(ta_spec_edge_request){program, resolved, s, c}, &edge)) continue;
            if (!ta_spec_summary_reserve(context, cache, edge.call->definition)) return false;
        }
    }
    if (cache->count == 0) return true;
    ta_spec_target_analysis *states = ta_allocate(program->scratch,
        (size_t)cache->count * sizeof *states, _Alignof(ta_spec_target_analysis));
    if (states == NULL) return false;
    ta_zero(states, (size_t)cache->count * sizeof *states);
    for (uint32_t i = 0; i < cache->count; ++i)
        if (!ta_spec_analyze_structure(context, cache->entries[i].definition, &states[i])) return false;
    ta_spec_analysis_propagate(cache, states);
    ta_spec_analysis_select(context, cache, states);
    for (uint32_t i = 0; i < cache->count; ++i) {
        ta_spec_target_analysis *state = &states[i];
        if (!state->eligible) continue;
        bool any = false;
        for (uint32_t p = 0; p < state->parameter_count; ++p) any = any || state->params[p].split;
        if (!any) continue;
        ta_spec_record_summary *summary = ta_allocate(program->scratch, sizeof *summary,
            _Alignof(ta_spec_record_summary));
        if (summary == NULL) return false;
        *summary = (ta_spec_record_summary){0};
        summary->definition = state->definition;
        summary->cost = state->cost;
        summary->parameter_count = (uint8_t)state->parameter_count;
        uint32_t forward_count = 0;
        for (uint32_t p = 0; p < state->parameter_count; ++p) {
            ta_spec_param_analysis *param = &state->params[p];
            if (!param->split) continue;
            summary->shapes[p] = param->shape;
            summary->optional[p] = param->optional;
            summary->needs_present[p] = param->needs_present;
            summary->used[p] = param->used;
            for (uint32_t r = 0; r < param->ref_count; ++r)
                if (param->refs[r].kind == TA_SPEC_REF_FORWARD) ++forward_count;
        }
        if (forward_count != 0) {
            uint32_t *dependencies = ta_allocate(program->scratch,
                (size_t)forward_count * sizeof *dependencies, _Alignof(uint32_t));
            if (dependencies == NULL) return false;
            uint32_t filled = 0;
            for (uint32_t p = 0; p < state->parameter_count; ++p) {
                ta_spec_param_analysis *param = &state->params[p];
                if (!param->split) continue;
                for (uint32_t r = 0; r < param->ref_count; ++r)
                    if (param->refs[r].kind == TA_SPEC_REF_FORWARD)
                        dependencies[filled++] = param->refs[r].call;
            }
            for (uint32_t a = 1; a < filled; ++a) {
                uint32_t value = dependencies[a], b = a;
                while (b > 0 && dependencies[b - 1] > value) {
                    dependencies[b] = dependencies[b - 1];
                    --b;
                }
                dependencies[b] = value;
            }
            for (uint32_t d = 0; d < filled; ++d) {
                if (summary->dependency_count != 0 &&
                    dependencies[summary->dependency_count - 1] == dependencies[d]) continue;
                dependencies[summary->dependency_count++] = dependencies[d];
            }
            summary->dependencies = dependencies;
        }
        cache->entries[i].summary = summary;
    }
    return true;
}

/* Candidate entries are ordered by cost, target, key, then discovery order: the order the
 * previous insertion sort gave distinct variants, without moving full variant structs. */
static bool ta_spec_selection_entry_less(const ta_spec_selection_entry *left,
    const ta_spec_selection_entry *right)
{
    if (left->cost != right->cost) return left->cost < right->cost;
    if (left->source != right->source) return left->source < right->source;
    if (left->key != right->key) return left->key < right->key;
    return left->order < right->order;
}

static void ta_spec_selection_sift(ta_spec_selection *selection, uint32_t root, uint32_t count)
{
    for (;;) {
        uint32_t child = root * 2u + 1u;
        if (child >= count) return;
        if (child + 1u < count &&
            ta_spec_selection_entry_less(&selection->entries[child], &selection->entries[child + 1u])) ++child;
        if (!ta_spec_selection_entry_less(&selection->entries[root], &selection->entries[child])) return;
        ta_spec_selection_entry swap = selection->entries[root];
        selection->entries[root] = selection->entries[child];
        selection->entries[child] = swap;
        root = child;
    }
}

/* Iterative heapsort: no recursion, no scratch array, and deterministic for equal entries. */
static void ta_spec_selection_sort(ta_spec_selection *selection)
{
    uint32_t count = selection->count;
    if (count < 2) return;
    for (uint32_t start = count / 2u; start > 0; --start)
        ta_spec_selection_sift(selection, start - 1u, count);
    for (uint32_t end = count; end > 1u; --end) {
        ta_spec_selection_entry swap = selection->entries[0];
        selection->entries[0] = selection->entries[end - 1u];
        selection->entries[end - 1u] = swap;
        ta_spec_selection_sift(selection, 0, end - 1u);
    }
}

/* Collect one compact candidate entry per resolved call edge; sorting and exact deduplication
 * happen after collection, and the body budget is applied only to a dependency-closed closure. */
static bool ta_spec_selection_add(ta_arena *arena, ta_spec_selection *selection,
    const ta_spec_selection_entry *entry)
{
    if (selection->count == selection->capacity) {
        uint32_t capacity = selection->capacity ? selection->capacity * 2 : 16;
        ta_spec_selection_entry *entries = ta_allocate(arena,
            (size_t)capacity * sizeof *entries, _Alignof(ta_spec_selection_entry));
        if (entries == NULL) return false;
        if (selection->count != 0)
            ta_copy(entries, selection->entries, (size_t)selection->count * sizeof *entries);
        selection->entries = entries;
        selection->capacity = capacity;
    }
    selection->entries[selection->count] = *entry;
    selection->entries[selection->count].order = selection->count;
    ++selection->count;
    return true;
}

/* One private body for a target and its combined components: source parameters, hidden record
 * field lanes and presence booleans, callback environment handles, and result lanes. */
static bool ta_spec_build_variant(const ta_spec_variant_request *request, ta_specialization_variant *variant)
{
    const ta_function *target = &request->program->functions[request->target];
    uint32_t source_count = target->parameter_count;
    if (source_count > TA_MAX_PARAMETERS) return false;
    const ta_spec_record_summary *summary = request->summary;
    if (summary != NULL && summary->parameter_count != source_count) summary = NULL;
    const ta_callback_edge *callbacks = request->callbacks;
    if (callbacks != NULL && callbacks->callback_count == 0) callbacks = NULL;
    if (callbacks != NULL && (source_count == 0 || source_count > TA_SOURCE_PARAMETERS)) return false;
    const ta_spec_result_summary *result = request->result;
    if (result != NULL && result->count < 2) result = NULL;
    bool split = false;
    for (uint32_t p = 0; p < source_count; ++p) split = split || (summary != NULL && summary->shapes[p] != NULL);
    if (!split && callbacks == NULL && result == NULL) return false;
    variant->source_parameter_count = (uint8_t)source_count;
    for (uint32_t p = 0; p < source_count; ++p) {
        variant->source_parameter_types[p] = target->parameter_types[p];
        variant->parameter_types[p] = target->parameter_types[p];
    }
    uint32_t hidden = source_count;
    if (summary != NULL) {
        for (uint32_t p = 0; p < source_count; ++p) {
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
    }
    if (callbacks != NULL) {
        uint32_t count = callbacks->callback_count;
        if (count == 0) return false;
        ta_callback_specialization *copied = ta_allocate(request->program->scratch,
            (size_t)count * sizeof *copied, _Alignof(ta_callback_specialization));
        if (copied == NULL) return false;
        ta_copy(copied, callbacks->callbacks, (size_t)count * sizeof *copied);
        variant->callbacks = copied;
        variant->callback_count = (uint8_t)count;
        for (uint32_t c = 0; c < variant->callback_count; ++c) {
            ta_callback_specialization *callback = &variant->callbacks[c];
            if (callback->callback_closure == 0 || callback->capture_count > TA_SOURCE_PARAMETERS) return false;
            if (hidden + callback->capture_count > TA_MAX_PARAMETERS) return false;
            callback->environment_base = (uint8_t)hidden;
            callback->environment_count = callback->capture_count;
            for (uint32_t k = 0; k < callback->capture_count; ++k) variant->parameter_types[hidden++] = TA_BOOLEAN;
        }
    }
    if (result != NULL) {
        variant->result.count = result->count;
        for (uint32_t f = 0; f < result->count; ++f) variant->result.types[f] = result->types[f];
        variant->result.layout = result->layout;
    }
    variant->parameter_count = (uint8_t)hidden;
    return true;
}

ta_specialization_variant *ta_specialization_variant_create(ta_program *program, uint32_t source, uint32_t cost)
{
    if (program == NULL || source >= program->definitions || cost == 0) return NULL;
    ta_specialization_variant *variant = ta_allocate(program->scratch, sizeof *variant, _Alignof(ta_specialization_variant));
    if (variant == NULL) return NULL;
    *variant = (ta_specialization_variant){.source = source, .definition = UINT32_MAX, .cost = cost,
        .callback_only = UINT32_MAX};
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
        .cost = cost, .closure = closure, .callback_only = UINT32_MAX};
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

static ta_specialization_plans *ta_spec_state(ta_program *program)
{
    if (program->specializations != NULL) return program->specializations;
    ta_specialization_plans *state = ta_allocate(program->scratch, sizeof *state, _Alignof(ta_specialization_plans));
    if (state == NULL) return NULL;
    *state = (ta_specialization_plans){0};
    program->specializations = state;
    return state;
}

bool ta_specialization_variant_ready(ta_program *program, ta_specialization_variant *variant)
{
    if (program == NULL || variant == NULL || variant->parameter_count > TA_MAX_PARAMETERS) return false;
    ta_specialization_plans *state = ta_spec_state(program);
    if (state == NULL) return false;
    if (state->variants == NULL) {
        state->variants = ta_allocate(program->scratch,
            TA_SPEC_VARIANTS_MAX * sizeof *state->variants, _Alignof(ta_specialization_variant *));
        if (state->variants == NULL) return false;
    }
    if (state->variant_count >= TA_SPEC_VARIANTS_MAX) return false;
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
    copy.infer_result = variant->closure == 0 && variant->result.count <= 1 && template->infer_result;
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
    state->variants[state->variant_count++] = variant;
    if (program->arity < variant->parameter_count) program->arity = variant->parameter_count;
    return true;
}

/* Sparse callback-target cache: each target reached by a call edge is analyzed once. */
static bool ta_callback_target_cache_grow(ta_callback_target_cache *cache)
{
    uint32_t capacity = cache->capacity ? cache->capacity * 2 : 8;
    ta_callback_target_entry *entries = ta_allocate(cache->program->scratch,
        (size_t)capacity * sizeof *entries, _Alignof(ta_callback_target_entry));
    if (entries == NULL) return false;
    if (cache->count != 0) ta_copy(entries, cache->entries, (size_t)cache->count * sizeof *entries);
    cache->entries = entries;
    cache->capacity = capacity;
    return true;
}

const ta_callback_target *ta_callback_target_for(ta_callback_target_cache *cache, uint32_t target)
{
    if (cache == NULL || cache->program == NULL || cache->unit == NULL) return NULL;
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[middle].target < target) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count && cache->entries[low].target == target) return cache->entries[low].info;
    if (cache->failed) return NULL;
    ta_callback_target *info = ta_allocate(cache->program->scratch, sizeof *info, _Alignof(ta_callback_target));
    if (info == NULL || !ta_callback_target_analyze(&(ta_callback_target_request){cache->unit, cache->program, target, info})) {
        cache->failed = true;
        return NULL;
    }
    if (cache->count == cache->capacity && !ta_callback_target_cache_grow(cache)) {
        cache->failed = true;
        return NULL;
    }
    if (low < cache->count)
        ta_copy(cache->entries + low + 1, cache->entries + low, (size_t)(cache->count - low) * sizeof *cache->entries);
    cache->entries[low] = (ta_callback_target_entry){.target = target, .info = info};
    ++cache->count;
    return info;
}

/* Sparse dense index of callback edges by (source, resolved call index), built once from the
 * callback planner's linked list; only sources with callback edges allocate a call-index array. */
static bool ta_callback_edge_index_build(ta_spec_context *context, const ta_callback_edge *edges,
                                         ta_callback_edge_index *index)
{
    *index = (ta_callback_edge_index){0};
    if (edges == NULL) return true;
    uint32_t source_count = context->compilation->source_count;
    index->sources = ta_allocate(context->program->scratch, (size_t)source_count * sizeof *index->sources,
        _Alignof(const ta_callback_edge **));
    index->counts = ta_allocate(context->program->scratch, (size_t)source_count * sizeof *index->counts,
        _Alignof(uint32_t));
    if (index->sources == NULL || index->counts == NULL) return false;
    ta_zero(index->sources, (size_t)source_count * sizeof *index->sources);
    ta_zero(index->counts, (size_t)source_count * sizeof *index->counts);
    index->source_count = source_count;
    for (const ta_callback_edge *edge = edges; edge != NULL; edge = edge->next) {
        if (edge->source >= source_count) continue;
        if (index->sources[edge->source] == NULL) {
            ta_source_facts *facts = edge->source < context->program->source_capacity ? context->program->sources[edge->source] : NULL;
            if (facts == NULL || facts->tree_facts == NULL) continue;
            uint32_t count = facts->tree_facts->resolved.call_count ? facts->tree_facts->resolved.call_count : 1;
            const ta_callback_edge **slot = ta_allocate(context->program->scratch,
                (size_t)count * sizeof *slot, _Alignof(const ta_callback_edge *));
            if (slot == NULL) return false;
            ta_zero(slot, (size_t)count * sizeof *slot);
            index->sources[edge->source] = slot;
            index->counts[edge->source] = facts->tree_facts->resolved.call_count;
        }
        if (edge->call < index->counts[edge->source]) index->sources[edge->source][edge->call] = edge;
    }
    return true;
}

static const ta_callback_edge *ta_callback_edge_for(const ta_callback_edge_index *index, uint32_t source, uint32_t call)
{
    if (index == NULL || index->sources == NULL || source >= index->source_count ||
        call >= index->counts[source]) return NULL;
    return index->sources[source][call];
}

static bool ta_spec_build_wanted(const ta_spec_variant_request *request, ta_specialization_variant *wanted)
{
    *wanted = (ta_specialization_variant){0};
    wanted->source = request->target;
    wanted->callback_only = UINT32_MAX;
    for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) {
        wanted->record_bases[p] = TA_SPECIALIZATION_NO_SLOT;
        wanted->record_presence[p] = TA_SPECIALIZATION_NO_SLOT;
    }
    if (request->target >= request->program->definitions) return false;
    if (!ta_spec_build_variant(request, wanted)) return false;
    wanted->cost = request->summary != NULL && request->summary->cost != 0 ? request->summary->cost :
        ta_spec_target_cost(request->program, request->target);
    if (wanted->cost == 0 || wanted->cost > TA_SPEC_VARIANT_COST_MAX) return false;
    wanted->key = ta_spec_variant_key(wanted);
    return true;
}

static const ta_specialization_variant *ta_spec_find_variant(const ta_program *program,
                                                             const ta_specialization_variant *wanted)
{
    const ta_specialization_plans *state = program->specializations;
    if (state == NULL || state->variants == NULL) return NULL;
    for (uint32_t at = 0; at < state->variant_count; ++at) {
        const ta_specialization_variant *existing = state->variants[at];
        if (existing->closure == 0 && wanted->closure == 0 && existing->source == wanted->source &&
            existing->key == wanted->key && ta_specialization_variant_equal(existing, wanted)) return existing;
    }
    return NULL;
}

/* The planned variant object with a definition, mutable for resolving its dependency links. */
static ta_specialization_variant *ta_spec_variant_at(ta_program *program, uint32_t definition)
{
    ta_specialization_plans *state = program != NULL ? program->specializations : NULL;
    if (state == NULL || state->variants == NULL) return NULL;
    for (uint32_t at = 0; at < state->variant_count; ++at)
        if (state->variants[at] != NULL && state->variants[at]->definition == definition)
            return state->variants[at];
    return NULL;
}

static ta_specialization_variant *ta_spec_create_variant(ta_program *program, const ta_specialization_variant *wanted)
{
    uint32_t old_functions = program->function_count;
    uint32_t old_variants = program->specializations != NULL ? program->specializations->variant_count : 0;
    uint32_t old_arity = program->arity;
    ta_specialization_variant *variant = ta_specialization_variant_create(program, wanted->source, wanted->cost);
    if (variant == NULL) return NULL;
    uint32_t source = variant->source, definition = variant->definition, cost = variant->cost;
    *variant = *wanted;
    variant->source = source;
    variant->definition = definition;
    variant->cost = cost;
    if (!ta_specialization_variant_ready(program, variant)) {
        program->function_count = old_functions;
        if (program->specializations != NULL) program->specializations->variant_count = old_variants;
        program->arity = old_arity;
        return NULL;
    }
    for (uint32_t c = 0; c < variant->callback_count; ++c) {
        ta_callback_specialization *callback = &variant->callbacks[c];
        if (callback->callback_closure == 0 || callback->callback_entry != 0) continue;
        ta_specialization_variant *entry = ta_specialization_variant_create_entry(program,
            callback->callback_closure, wanted->cost);
        if (entry == NULL) goto fail;
        entry->callback_entry = callback;
        entry->parameter_count = (uint8_t)(callback->callback_parameters + callback->capture_count);
        for (uint32_t k = 0; k < callback->capture_count; ++k)
            entry->parameter_types[callback->callback_parameters + k] = TA_BOOLEAN;
        if (!ta_specialization_variant_ready(program, entry)) goto fail;
        callback->callback_entry = entry->definition;
    }
    return variant;
fail:
    for (uint32_t c = 0; c < variant->callback_count; ++c) {
        ta_callback_specialization *callback = &variant->callbacks[c];
        if (callback->callback_entry >= old_functions && callback->callback_entry < program->function_count)
            callback->callback_entry = 0;
    }
    program->function_count = old_functions;
    if (program->specializations != NULL) program->specializations->variant_count = old_variants;
    program->arity = old_arity;
    return NULL;
}

static bool ta_spec_plan_equal(const ta_call_specialization *left, const ta_call_specialization *right)
{
    if (left->target != right->target || left->variant != right->variant || left->flags != right->flags ||
        left->callback_count != right->callback_count || left->callbacks != right->callbacks) return false;
    if (left->result.consumer != right->result.consumer || left->result.consumed != right->result.consumed ||
        left->result.member != right->result.member) return false;
    for (uint32_t f = 0; f < left->result.consumed; ++f)
        if (left->result.fields[f] != right->result.fields[f]) return false;
    return true;
}

static bool ta_spec_plan_capacity(ta_program *program)
{
    ta_specialization_plans *state = ta_spec_state(program);
    if (state == NULL) return false;
    if (state->plan_count < state->plan_capacity) return true;
    uint32_t capacity = state->plan_capacity ? state->plan_capacity * 2 : 8;
    ta_call_specialization **plans = ta_allocate(program->scratch, (size_t)capacity * sizeof *plans,
        _Alignof(ta_call_specialization *));
    if (plans == NULL) return false;
    if (state->plan_count != 0)
        ta_copy(plans, state->plans, (size_t)state->plan_count * sizeof *plans);
    state->plans = plans;
    state->plan_capacity = capacity;
    return true;
}

/* Shared compact plan record; returns its one-based ID (0 on allocation failure). */
static uint32_t ta_spec_plan_for(ta_program *program, const ta_call_specialization *wanted)
{
    ta_specialization_plans *state = ta_spec_state(program);
    if (state == NULL) return 0;
    for (uint32_t at = 0; at < state->plan_count; ++at)
        if (ta_spec_plan_equal(state->plans[at], wanted)) return at + 1;
    if (!ta_spec_plan_capacity(program)) return 0;
    state = program->specializations;
    ta_call_specialization *plan = ta_allocate(program->scratch, sizeof *plan, _Alignof(ta_call_specialization));
    if (plan == NULL) return 0;
    *plan = *wanted;
    plan->next = state->call_specializations;
    state->call_specializations = plan;
    state->plans[state->plan_count++] = plan;
    return state->plan_count;
}

static bool ta_spec_assign(ta_spec_context *context, const ta_spec_assignment *assignment)
{
    ta_program *program = context->program;
    uint32_t source_count = context->compilation->source_count;
    if (assignment->source >= source_count) return false;
    ta_specialization_plans *state = ta_spec_state(program);
    if (state == NULL) return false;
    if (state->call_ids == NULL) {
        state->call_ids = ta_allocate(program->scratch,
            (size_t)source_count * sizeof *state->call_ids, _Alignof(uint32_t *));
        state->call_counts = ta_allocate(program->scratch,
            (size_t)source_count * sizeof *state->call_counts, _Alignof(uint32_t));
        if (state->call_ids == NULL || state->call_counts == NULL) return false;
        ta_zero(state->call_ids, (size_t)source_count * sizeof *state->call_ids);
        ta_zero(state->call_counts, (size_t)source_count * sizeof *state->call_counts);
        state->source_count = source_count;
    }
    if (state->call_ids[assignment->source] == NULL) {
        uint32_t count = assignment->call_count ? assignment->call_count : 1;
        uint32_t *ids = ta_allocate(program->scratch, (size_t)count * sizeof *ids, _Alignof(uint32_t));
        if (ids == NULL) return false;
        ta_zero(ids, (size_t)count * sizeof *ids);
        state->call_ids[assignment->source] = ids;
        state->call_counts[assignment->source] = assignment->call_count;
    }
    if (assignment->call >= state->call_counts[assignment->source]) return false;
    state->call_ids[assignment->source][assignment->call] = assignment->plan_id;
    return true;
}

/* Fills one resolved call's borrowed edge and returns whether it is a proven direct target: a bare
 * call or a receiver-independent member call whose namespace/field path the resolver proved
 * side-effect free, using the linked definition from the resolver instead of resolving the binding
 * again. The edge's flags and target stay readable from out->call even when rejected. */
static bool ta_spec_edge_read(const ta_spec_edge_request *request, ta_spec_call_edge *out)
{
    const ta_resolved_source *resolved = request->resolved;
    if (resolved == NULL || request->call >= resolved->call_count) return false;
    const ta_resolved_call *edge = &resolved->calls[request->call];
    bool member = edge->first != edge->end;
    *out = (ta_spec_call_edge){.call = edge, .source = request->source, .index = request->call,
        .receiver_independent = !member};
    if (edge->definition >= request->program->definitions) return false;
    if (member) {
        if (edge->end <= edge->first || edge->end > resolved->step_count) return false;
        out->receiver_independent = ta_call_receiver_independent(request->program, edge->definition);
        if (!out->receiver_independent) return false;
    }
    if (edge->construct || edge->optional || edge->tagged || edge->direct_eval || edge->spread) return false;
    return edge->reference < resolved->reference_count;
}

/* Whether the caller's WebAssembly body is compiled as explicit continuation states. A private
 * multi-result call's lane targets are ordinary locals in the emitted call, while saved locals
 * live in the suspend frame; decline the result plan before lowering so such callers keep the
 * ordinary record-returning call on every target. */
static bool ta_spec_suspending_caller(const ta_program *program, const ta_resolved_source *resolved,
                                      uint32_t function_index)
{
    if (program == NULL) return false;
    const ta_function *module_body = program->module_body != 0 && program->module_body <= program->function_count ?
        &program->functions[program->module_body - 1] : NULL;
    if (resolved == NULL || function_index >= resolved->function_count) return module_body != NULL;
    uint32_t definition = resolved->functions[function_index].definition;
    if (definition == TA_RESOLVE_NONE || definition >= program->definitions) return module_body != NULL;
    return ta_function_suspends(&program->functions[definition], module_body);
}

/* Resolves one call edge's specialization components: record splits, callback specialization,
 * and a private multi-result return when the call's consumer is usable. */
static ta_spec_edge_outcome ta_spec_edge_wanted(const ta_spec_edge_query *query, ta_spec_candidate *out)
{
    if (!ta_spec_edge_read(&(ta_spec_edge_request){query->context->program, query->resolved,
            query->source, query->call}, &out->edge)) return TA_SPEC_EDGE_SKIP;
    const ta_resolved_call *edge = out->edge.call;
    ta_spec_summary_query summary = {.target = edge->definition};
    if (!ta_spec_summary_get(query->context, query->summaries, &summary)) return TA_SPEC_EDGE_FAILED;
    const ta_callback_edge *callbacks = ta_callback_edge_for(query->callback_index, query->source, query->call);
    if (callbacks != NULL && callbacks->target != edge->definition) callbacks = NULL;
    ta_spec_result_summary *result_summary = NULL;
    if (!ta_spec_result_get(query->context, edge->definition, &result_summary))
        return TA_SPEC_EDGE_FAILED;
    ta_result_consumer consumer = {0};
    bool has_result = false;
    if (result_summary != NULL && result_summary->count >= 2 &&
        !ta_spec_suspending_caller(query->context->program, query->resolved, edge->function)) {
        ta_spec_consumer_request consumer_request = {query->context, query->source, query->resolved, edge,
            result_summary, &consumer};
        if (ta_spec_result_consumer(&consumer_request) || ta_spec_result_return_consumer(&consumer_request)) {
            if (!ta_spec_result_layout(query->context, result_summary, edge->definition)) return TA_SPEC_EDGE_FAILED;
            has_result = true;
        }
    }
    if (summary.summary == NULL && callbacks == NULL && !has_result) return TA_SPEC_EDGE_SKIP;
    if (!ta_spec_build_wanted(&(ta_spec_variant_request){query->context->program, edge->definition,
            summary.summary, callbacks, has_result ? result_summary : NULL}, &out->wanted)) return TA_SPEC_EDGE_SKIP;
    out->callbacks = callbacks;
    out->result = consumer;
    out->has_result = has_result;
    return TA_SPEC_EDGE_WANTED;
}

typedef struct {
    ta_spec_context *context;
    ta_spec_summary_cache *summaries;
    const ta_callback_edge_index *callback_index;
} ta_spec_selection_view;

/* Rebuild a compact candidate's full variant from its representative resolved call edge. */
static ta_spec_edge_outcome ta_spec_selection_wanted(const ta_spec_selection_view *view,
    const ta_spec_selection_entry *entry, ta_specialization_variant *wanted)
{
    ta_program *program = view->context->program;
    if (entry->call_source >= program->source_capacity) return TA_SPEC_EDGE_FAILED;
    ta_source_facts *facts = program->sources[entry->call_source];
    if (facts == NULL || facts->tree_facts == NULL) return TA_SPEC_EDGE_FAILED;
    ta_spec_candidate candidate;
    ta_spec_edge_outcome outcome = ta_spec_edge_wanted(&(ta_spec_edge_query){view->context,
        &facts->tree_facts->resolved, view->summaries, view->callback_index, entry->call_source,
        entry->call}, &candidate);
    if (outcome == TA_SPEC_EDGE_WANTED) *wanted = candidate.wanted;
    return outcome;
}

/* Callback forwarding sites of one source function, computed once: calls that pass a
 * callback-capable formal of the function to a callback-capable callee formal, with the
 * argument-to-parameter map needed to compose a callee's split record parameter. */
typedef struct {
    uint32_t call, target, site_first;
    uint8_t argument_count, site_count;
    uint8_t source_parameter[TA_MAX_PARAMETERS]; /* Argument ordinal to source formal ordinal, or 0xFF. */
    bool relation_parameters;
} ta_spec_forward_call;

typedef struct {
    uint8_t parameter;       /* Source formal ordinal. */
    uint32_t source_binding; /* Source formal binding. */
    uint8_t argument;        /* Call argument ordinal. */
    uint32_t target_binding; /* Callee formal binding. */
} ta_spec_forward_site;

typedef struct {
    uint32_t definition;
    ta_spec_forward_call *calls;
    uint32_t call_count;
    ta_spec_forward_site *sites;
} ta_spec_forward_entry;

typedef struct {
    ta_spec_forward_entry *entries;
    uint32_t count, capacity;
    bool failed;
} ta_spec_forward_cache;

typedef struct {
    ta_spec_context *context;
    ta_callback_target_cache *targets;
    uint32_t definition;
} ta_spec_forward_site_query;

typedef struct {
    uint32_t call, parameter;
    uint8_t argument;
} ta_spec_forward_argument;

static bool ta_spec_forward_cache_grow(ta_spec_forward_cache *cache, ta_program *program)
{
    uint32_t capacity = cache->capacity ? cache->capacity * 2 : 8;
    ta_spec_forward_entry *entries = ta_allocate(program->scratch,
        (size_t)capacity * sizeof *entries, _Alignof(ta_spec_forward_entry));
    if (entries == NULL) return false;
    if (cache->count != 0) ta_copy(entries, cache->entries, (size_t)cache->count * sizeof *entries);
    cache->entries = entries;
    cache->capacity = capacity;
    return true;
}

static bool ta_spec_forward_build(const ta_spec_forward_site_query *query, ta_spec_forward_entry *entry)
{
    ta_program *program = query->context->program;
    *entry = (ta_spec_forward_entry){.definition = query->definition};
    uint32_t definition = query->definition;
    if (definition >= program->definitions) return true;
    const ta_function *function = &program->functions[definition];
    if (function->specialization != NULL || function->generator || function->async || function->names_arguments ||
        !ta_plain_parameters(function) || function->parameter_count == 0 ||
        function->parameter_count > TA_MAX_PARAMETERS || function->source >= program->source_capacity ||
        program->sources[function->source] == NULL || program->sources[function->source]->tree_facts == NULL)
        return true;
    const ta_resolved_source *resolved = &program->sources[function->source]->tree_facts->resolved;
    uint32_t own = ta_resolve_function_of(resolved, function->text_start, function->text_end);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].sees_eval) return true;
    const ta_callback_target *source_info = ta_callback_target_for(query->targets, definition);
    if (query->targets->failed) return false;
    if (source_info == NULL || source_info->state != 1) return true;
    uint32_t bindings[TA_MAX_PARAMETERS];
    for (uint32_t p = 0; p < function->parameter_count; ++p) bindings[p] = TA_RESOLVE_NONE;
    const ta_resolved_relations *relations = &resolved->relations;
    bool resolved_parameters = relations->parameter_first != NULL && relations->parameter_count != NULL &&
        relations->parameters != NULL && own < resolved->function_count &&
        relations->parameter_count[own] == function->parameter_count;
    if (resolved_parameters) {
        for (uint32_t p = 0; p < function->parameter_count; ++p)
            bindings[p] = relations->parameters[relations->parameter_first[own] + p];
    } else {
        uint32_t scope = resolved->functions[own].scope;
        for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE;
             binding = resolved->bindings[binding].next) {
            const ta_resolved_binding *binding_entry = &resolved->bindings[binding];
            if (binding_entry->kind != TA_BIND_PARAMETER) continue;
            for (uint32_t p = 0; p < function->parameter_count; ++p) {
                if (function->parameters[p].length == 0 ||
                    !ta_equal(binding_entry->name, function->parameters[p])) continue;
                bindings[p] = binding;
            }
        }
    }
    bool callback_formal[TA_MAX_PARAMETERS] = {0};
    for (uint32_t at = 0; at < source_info->count; ++at)
        if (source_info->parameters[at] < function->parameter_count)
            callback_formal[source_info->parameters[at]] = true;
    uint32_t reference_first = ta_tree_first_reference(resolved, function->text_start);
    uint32_t argument_count = 0;
    for (uint32_t r = reference_first; r < resolved->reference_count &&
         resolved->references[r].start < function->text_end; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->function != own || reference->call == TA_RESOLVE_NONE ||
            reference->call >= resolved->call_count || reference->argument >= TA_MAX_PARAMETERS) continue;
        for (uint32_t p = 0; p < function->parameter_count; ++p)
            if (bindings[p] == reference->binding) {
                ++argument_count;
                break;
            }
    }
    if (argument_count == 0) return true;
    ta_spec_forward_argument *arguments = ta_allocate(program->scratch,
        (size_t)argument_count * sizeof *arguments, _Alignof(ta_spec_forward_argument));
    uint32_t *offsets = ta_allocate(program->scratch,
        (size_t)(resolved->call_count + 1u) * sizeof *offsets, _Alignof(uint32_t));
    if (arguments == NULL || offsets == NULL) return false;
    ta_zero(offsets, (size_t)(resolved->call_count + 1u) * sizeof *offsets);
    uint32_t filled = 0;
    for (uint32_t r = reference_first; r < resolved->reference_count &&
         resolved->references[r].start < function->text_end; ++r) {
        const ta_resolved_reference *reference = &resolved->references[r];
        if (reference->function != own || reference->call == TA_RESOLVE_NONE ||
            reference->call >= resolved->call_count || reference->argument >= TA_MAX_PARAMETERS) continue;
        uint32_t parameter = UINT32_MAX;
        for (uint32_t p = 0; p < function->parameter_count; ++p)
            if (bindings[p] == reference->binding) {
                parameter = p;
                break;
            }
        if (parameter == UINT32_MAX) continue;
        arguments[filled++] = (ta_spec_forward_argument){.call = reference->call, .parameter = parameter,
            .argument = reference->argument};
        ++offsets[reference->call + 1u];
    }
    for (uint32_t c = 0; c < resolved->call_count; ++c) offsets[c + 1u] += offsets[c];
    ta_spec_forward_argument *ordered = ta_allocate(program->scratch,
        (size_t)filled * sizeof *ordered, _Alignof(ta_spec_forward_argument));
    uint32_t *cursor = ta_allocate(program->scratch,
        (size_t)resolved->call_count * sizeof *cursor, _Alignof(uint32_t));
    if (ordered == NULL || cursor == NULL) return false;
    for (uint32_t c = 0; c < resolved->call_count; ++c) cursor[c] = offsets[c];
    for (uint32_t at = 0; at < filled; ++at) ordered[cursor[arguments[at].call]++] = arguments[at];
    ta_spec_forward_call *calls = ta_allocate(program->scratch,
        (size_t)resolved->call_count * sizeof *calls, _Alignof(ta_spec_forward_call));
    ta_spec_forward_site *sites = ta_allocate(program->scratch,
        (size_t)filled * sizeof *sites, _Alignof(ta_spec_forward_site));
    if (calls == NULL || sites == NULL) return false;
    bool relation_parameters = relations->parameter_first != NULL && relations->parameter_count != NULL &&
        relations->parameters != NULL && own < resolved->function_count;
    uint32_t call_count = 0, site_count = 0;
    for (uint32_t c = 0; c < resolved->call_count; ++c) {
        const ta_resolved_call *edge = &resolved->calls[c];
        if (edge->function != own || edge->construct || edge->optional || edge->tagged ||
            edge->direct_eval || edge->spread || edge->argument_count > TA_SOURCE_PARAMETERS) continue;
        uint32_t target = edge->definition;
        if (target == TA_RESOLVE_NONE || target >= program->definitions) continue;
        if (edge->first != edge->end && !ta_call_receiver_independent(program, target)) continue;
        if (offsets[c] == offsets[c + 1u]) continue;
        const ta_callback_target *info = ta_callback_target_for(query->targets, target);
        if (query->targets->failed) return false;
        if (info == NULL || info->state != 1) continue;
        uint8_t source_parameter[TA_MAX_PARAMETERS];
        for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p) source_parameter[p] = 0xFF;
        for (uint32_t at = offsets[c]; at < offsets[c + 1u]; ++at) {
            const ta_spec_forward_argument *argument = &ordered[at];
            if (argument->argument < TA_MAX_PARAMETERS && source_parameter[argument->argument] == 0xFF)
                source_parameter[argument->argument] = (uint8_t)argument->parameter;
        }
        uint32_t first_site = site_count;
        for (uint32_t a = 0; a < edge->argument_count && a < TA_MAX_PARAMETERS; ++a) {
            uint8_t parameter = source_parameter[a];
            if (parameter == 0xFF || !callback_formal[parameter]) continue;
            uint32_t formal = info->count;
            for (uint32_t index = 0; index < info->count; ++index)
                if (info->parameters[index] == a) {
                    formal = index;
                    break;
                }
            if (formal == info->count) continue;
            sites[site_count++] = (ta_spec_forward_site){.parameter = parameter,
                .source_binding = bindings[parameter], .argument = (uint8_t)a,
                .target_binding = info->bindings[formal]};
        }
        if (site_count == first_site) continue;
        ta_spec_forward_call *call = &calls[call_count++];
        *call = (ta_spec_forward_call){.call = c, .target = target, .site_first = first_site,
            .argument_count = (uint8_t)edge->argument_count, .site_count = (uint8_t)(site_count - first_site),
            .relation_parameters = relation_parameters};
        ta_copy(call->source_parameter, source_parameter, TA_MAX_PARAMETERS);
    }
    entry->calls = calls;
    entry->call_count = call_count;
    entry->sites = sites;
    return true;
}

/* Sparse per-definition forwarding cache: a source function's forwarding sites are collected
 * once and reused by every variant closure that forwards its callback formals. */
static const ta_spec_forward_entry *ta_spec_forward_for(ta_spec_forward_cache *cache,
    const ta_spec_forward_site_query *query)
{
    if (cache == NULL || query == NULL || query->context == NULL || query->context->program == NULL) return NULL;
    ta_program *program = query->context->program;
    uint32_t low = 0, high = cache->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (cache->entries[middle].definition < query->definition) low = middle + 1;
        else high = middle;
    }
    if (low < cache->count && cache->entries[low].definition == query->definition) return &cache->entries[low];
    if (cache->failed) return NULL;
    ta_spec_forward_entry entry;
    if (!ta_spec_forward_build(query, &entry)) {
        cache->failed = true;
        return NULL;
    }
    if (cache->count == cache->capacity && !ta_spec_forward_cache_grow(cache, program)) {
        cache->failed = true;
        return NULL;
    }
    if (low < cache->count)
        ta_copy(cache->entries + low + 1, cache->entries + low, (size_t)(cache->count - low) * sizeof *cache->entries);
    cache->entries[low] = entry;
    ++cache->count;
    return &cache->entries[low];
}

typedef struct {
    uint32_t owner;      /* Closure index of the forwarding parent variant. */
    uint32_t call, target;
    uint32_t index;      /* Dependency closure index, or UINT32_MAX. */
    uint32_t definition; /* Existing dependency definition, or UINT32_MAX. */
} ta_spec_closure_forward;

typedef struct {
    uint32_t owner;
    uint32_t index;
    uint32_t definition;
} ta_spec_closure_callback_only;

typedef struct {
    ta_spec_context *context;
    ta_spec_summary_cache *summaries;
    const ta_callback_edge_index *callback_index;
    ta_callback_target_cache *callback_targets;
    ta_spec_forward_cache *forwards;
    ta_program *program;
    ta_specialization_variant variants[TA_SPEC_VARIANTS_MAX];
    uint32_t count;
    ta_spec_closure_forward *forward_links;
    uint32_t forward_link_count, forward_link_capacity;
    ta_spec_closure_callback_only *callback_links;
    uint32_t callback_link_count, callback_link_capacity;
    bool overflow, failed;
} ta_spec_closure;

typedef struct {
    uint32_t variant, next;
    const ta_resolved_source *resolved;
    uint32_t source;
    const ta_spec_record_summary *summary;
    bool callback_only, forwarding_done, result_done;
} ta_spec_closure_frame;

typedef struct {
    const ta_spec_closure *closure;
    const ta_specialization_plans *state;
    uint32_t total_cost;
} ta_spec_budget_query;

static bool ta_spec_variant_same(const ta_specialization_variant *left, const ta_specialization_variant *right)
{
    return left->source == right->source && left->key == right->key && ta_specialization_variant_equal(left, right);
}

/* Equal variants sort together by cost, target and key. Keep the first occurrence in discovery
 * order; rebuild variants only for groups that share a key, so distinct callback captures and
 * result variants (which have different keys) stay separate and exact equality still guards hash
 * collisions. */
static bool ta_spec_selection_dedup(const ta_spec_selection_view *view, ta_spec_selection *selection)
{
    uint32_t write = 0, at = 0;
    while (at < selection->count) {
        uint32_t end = at + 1u;
        while (end < selection->count &&
               selection->entries[end].cost == selection->entries[at].cost &&
               selection->entries[end].source == selection->entries[at].source &&
               selection->entries[end].key == selection->entries[at].key) ++end;
        if (end - at == 1u) {
            selection->entries[write++] = selection->entries[at];
            at = end;
            continue;
        }
        ta_specialization_variant first;
        ta_spec_edge_outcome outcome = ta_spec_selection_wanted(view, &selection->entries[at], &first);
        if (outcome == TA_SPEC_EDGE_FAILED) return false;
        if (outcome != TA_SPEC_EDGE_WANTED) {
            at = end;
            continue;
        }
        uint32_t group_start = write;
        selection->entries[write++] = selection->entries[at];
        for (uint32_t k = at + 1u; k < end; ++k) {
            ta_specialization_variant current;
            outcome = ta_spec_selection_wanted(view, &selection->entries[k], &current);
            if (outcome == TA_SPEC_EDGE_FAILED) return false;
            if (outcome != TA_SPEC_EDGE_WANTED) continue;
            bool duplicate = ta_spec_variant_same(&first, &current);
            for (uint32_t r = group_start; !duplicate && r < write; ++r) {
                ta_specialization_variant kept;
                outcome = ta_spec_selection_wanted(view, &selection->entries[r], &kept);
                if (outcome == TA_SPEC_EDGE_FAILED) return false;
                if (outcome == TA_SPEC_EDGE_WANTED && ta_spec_variant_same(&kept, &current)) duplicate = true;
            }
            if (!duplicate) selection->entries[write++] = selection->entries[k];
        }
        at = end;
    }
    selection->count = write;
    return true;
}

static bool ta_spec_closure_contains(const ta_spec_closure *closure, const ta_specialization_variant *wanted)
{
    for (uint32_t at = 0; at < closure->count; ++at)
        if (ta_spec_variant_same(&closure->variants[at], wanted)) return true;
    return false;
}

static bool ta_spec_closure_append(ta_spec_closure *closure, const ta_specialization_variant *wanted)
{
    if (ta_spec_find_variant(closure->program, wanted) != NULL) return false;
    if (ta_spec_closure_contains(closure, wanted)) return false;
    if (closure->count >= TA_SPEC_VARIANTS_MAX) {
        closure->overflow = true;
        return false;
    }
    closure->variants[closure->count++] = *wanted;
    return true;
}

typedef struct {
    uint32_t index, definition;
    bool added;
} ta_spec_dependency;

/* Locate or append a closure dependency: an existing program variant yields its definition, a
 * variant already in this closure yields its index, and a new one is appended. */
static ta_spec_dependency ta_spec_closure_dependency(ta_spec_closure *closure,
    const ta_specialization_variant *wanted)
{
    ta_spec_dependency out = {.index = UINT32_MAX, .definition = UINT32_MAX};
    const ta_specialization_variant *existing = ta_spec_find_variant(closure->program, wanted);
    if (existing != NULL) {
        out.definition = existing->definition;
        return out;
    }
    for (uint32_t at = 0; at < closure->count; ++at)
        if (ta_spec_variant_same(&closure->variants[at], wanted)) {
            out.index = at;
            return out;
        }
    if (closure->count >= TA_SPEC_VARIANTS_MAX) {
        closure->overflow = true;
        return out;
    }
    closure->variants[closure->count] = *wanted;
    out.index = closure->count++;
    out.added = true;
    return out;
}

static bool ta_spec_closure_link_forward(ta_spec_closure *closure, const ta_spec_closure_forward *link)
{
    if (closure->forward_link_count == closure->forward_link_capacity) {
        uint32_t capacity = closure->forward_link_capacity ? closure->forward_link_capacity * 2 : 8;
        ta_spec_closure_forward *links = ta_allocate(closure->program->scratch,
            (size_t)capacity * sizeof *links, _Alignof(ta_spec_closure_forward));
        if (links == NULL) return false;
        if (closure->forward_link_count != 0)
            ta_copy(links, closure->forward_links, (size_t)closure->forward_link_count * sizeof *links);
        closure->forward_links = links;
        closure->forward_link_capacity = capacity;
    }
    closure->forward_links[closure->forward_link_count++] = *link;
    return true;
}

static bool ta_spec_closure_link_callback_only(ta_spec_closure *closure,
    const ta_spec_closure_callback_only *link)
{
    if (closure->callback_link_count == closure->callback_link_capacity) {
        uint32_t capacity = closure->callback_link_capacity ? closure->callback_link_capacity * 2 : 4;
        ta_spec_closure_callback_only *links = ta_allocate(closure->program->scratch,
            (size_t)capacity * sizeof *links, _Alignof(ta_spec_closure_callback_only));
        if (links == NULL) return false;
        if (closure->callback_link_count != 0)
            ta_copy(links, closure->callback_links, (size_t)closure->callback_link_count * sizeof *links);
        closure->callback_links = links;
        closure->callback_link_capacity = capacity;
    }
    closure->callback_links[closure->callback_link_count++] = *link;
    return true;
}

/* Load the recorded forwarding dependencies for one closure variant. Only a record-split
 * variant forwards record fields; callback variants have no record dependencies. */
static bool ta_spec_closure_frame_init(const ta_spec_closure *closure, uint32_t variant,
    ta_spec_closure_frame *frame)
{
    *frame = (ta_spec_closure_frame){.variant = variant};
    const ta_specialization_variant *wanted = &closure->variants[variant];
    if (wanted->source >= closure->program->definitions ||
        wanted->source_parameter_count > TA_MAX_PARAMETERS) return false;
    const ta_function *function = &closure->program->functions[wanted->source];
    if (function->source >= closure->program->source_capacity) return false;
    const ta_source_facts *facts = closure->program->sources[function->source];
    if (facts == NULL || facts->tree_facts == NULL) return false;
    frame->resolved = &facts->tree_facts->resolved;
    frame->source = function->source;
    uint32_t index = ta_spec_analysis_index(closure->summaries, wanted->source);
    if (index == UINT32_MAX) return false;
    const ta_spec_record_summary *summary = closure->summaries->entries[index].summary;
    bool splits = false;
    for (uint32_t p = 0; p < wanted->source_parameter_count && !splits; ++p)
        splits = wanted->record_shapes[p] != NULL;
    if (!splits) return true;
    if (summary == NULL || summary->parameter_count != wanted->source_parameter_count) return false;
    frame->summary = summary;
    return true;
}

/* Add wanted and every variant its body needs: forwarded split record parameters, the
 * callback-only variant of a joint record+callback plan, callback formals forwarded through
 * helper calls, and multi-result returns through the return-call IDs recorded during result
 * analysis. Record dependencies come from the summary's recorded call IDs and callback
 * forwarding sites from the per-definition cache; an explicit stack keeps traversal iterative,
 * and a cycle stops at the first occurrence. */
static void ta_spec_closure_add(ta_spec_closure *closure, const ta_specialization_variant *wanted)
{
    if (closure->failed || closure->overflow) return;
    if (!ta_spec_closure_append(closure, wanted)) return;
    ta_spec_closure_frame stack[TA_SPEC_VARIANTS_MAX];
    uint32_t depth = 0;
    if (!ta_spec_closure_frame_init(closure, closure->count - 1, &stack[depth])) {
        closure->failed = true;
        return;
    }
    ++depth;
    while (depth != 0) {
        ta_spec_closure_frame *frame = &stack[depth - 1];
        const ta_specialization_variant *current = &closure->variants[frame->variant];
        if (frame->summary != NULL && frame->next < frame->summary->dependency_count) {
            uint32_t call = frame->summary->dependencies[frame->next++];
            if (call >= frame->resolved->call_count) {
                closure->failed = true;
                return;
            }
            ta_spec_candidate dependency;
            ta_spec_edge_outcome outcome = ta_spec_edge_wanted(&(ta_spec_edge_query){closure->context,
                frame->resolved, closure->summaries, closure->callback_index, frame->source, call}, &dependency);
            if (outcome != TA_SPEC_EDGE_WANTED) {
                closure->failed = true;
                return;
            }
            ta_spec_dependency located = ta_spec_closure_dependency(closure, &dependency.wanted);
            if (closure->overflow) return;
            if (!located.added) continue;
            if (!ta_spec_closure_frame_init(closure, closure->count - 1, &stack[depth])) {
                closure->failed = true;
                return;
            }
            ++depth;
            continue;
        }
        if (!frame->result_done && current->result.count > 1) {
            frame->result_done = true;
            uint32_t return_count = 0;
            const ta_spec_result_return *returns = ta_spec_result_returns(closure->context, current->source,
                &return_count);
            for (uint32_t r = 0; r < return_count; ++r) {
                uint32_t call = returns[r].call;
                if (call >= frame->resolved->call_count) {
                    closure->failed = true;
                    return;
                }
                ta_spec_candidate dependency;
                ta_spec_edge_outcome outcome = ta_spec_edge_wanted(&(ta_spec_edge_query){closure->context,
                    frame->resolved, closure->summaries, closure->callback_index, frame->source, call}, &dependency);
                if (outcome == TA_SPEC_EDGE_FAILED) {
                    closure->failed = true;
                    return;
                }
                if (outcome != TA_SPEC_EDGE_WANTED) continue;
                ta_spec_dependency located = ta_spec_closure_dependency(closure, &dependency.wanted);
                if (closure->overflow) return;
                if (!located.added) continue;
                if (!ta_spec_closure_frame_init(closure, closure->count - 1, &stack[depth])) {
                    closure->failed = true;
                    return;
                }
                ++depth;
            }
            continue;
        }
        bool joint_record = false;
        for (uint32_t p = 0; p < current->source_parameter_count && !joint_record; ++p)
            joint_record = current->record_shapes[p] != NULL;
        if (!frame->callback_only && joint_record && current->callback_count != 0) {
            frame->callback_only = true;
            ta_callback_edge edge = {.target = current->source, .callback_count = current->callback_count,
                .callbacks = current->callbacks};
            ta_specialization_variant callback_only;
            if (!ta_spec_build_wanted(&(ta_spec_variant_request){.program = closure->program,
                    .target = current->source, .callbacks = &edge}, &callback_only)) {
                closure->failed = true;
                return;
            }
            ta_spec_dependency located = ta_spec_closure_dependency(closure, &callback_only);
            if (closure->overflow) return;
            if (!ta_spec_closure_link_callback_only(closure, &(ta_spec_closure_callback_only){
                    .owner = frame->variant, .index = located.index, .definition = located.definition})) {
                closure->failed = true;
                return;
            }
            if (located.added) {
                if (!ta_spec_closure_frame_init(closure, closure->count - 1, &stack[depth])) {
                    closure->failed = true;
                    return;
                }
                ++depth;
            }
            continue;
        }
        if (frame->forwarding_done || current->callback_count == 0) {
            --depth;
            continue;
        }
        frame->forwarding_done = true;
        const ta_spec_forward_entry *forwards = ta_spec_forward_for(closure->forwards,
            &(ta_spec_forward_site_query){closure->context, closure->callback_targets, current->source});
        if (closure->forwards->failed) {
            closure->failed = true;
            return;
        }
        for (uint32_t fc = 0; forwards != NULL && fc < forwards->call_count; ++fc) {
            const ta_spec_forward_call *forward = &forwards->calls[fc];
            ta_callback_specialization forwarded[TA_SOURCE_PARAMETERS];
            uint32_t forwarded_count = 0;
            for (uint32_t cb = 0; cb < current->callback_count; ++cb) {
                const ta_callback_specialization *source = &current->callbacks[cb];
                for (uint32_t at = 0; at < forward->site_count; ++at) {
                    const ta_spec_forward_site *site = &forwards->sites[forward->site_first + at];
                    if (site->source_binding != source->formal_binding ||
                        site->parameter + 1u != source->parameter) continue;
                    forwarded[forwarded_count++] = (ta_callback_specialization){
                        .parameter = (uint8_t)(site->argument + 1),
                        .formal_binding = site->target_binding,
                        .callback_source = source->callback_source,
                        .callback_start = source->callback_start,
                        .callback_closure = source->callback_closure,
                        .callback_parameters = source->callback_parameters,
                        .environment_count = source->capture_count,
                        .capture_count = source->capture_count,
                        .captures = source->captures};
                    break;
                }
            }
            if (forwarded_count == 0) continue;
            ta_callback_edge callback_edge = {.target = forward->target,
                .callback_count = (uint8_t)forwarded_count, .callbacks = forwarded};
            ta_spec_summary_query query = {.target = forward->target};
            if (!ta_spec_summary_get(closure->context, closure->summaries, &query)) {
                closure->failed = true;
                return;
            }
            if (query.summary != NULL) {
                bool split_ok = forward->relation_parameters;
                for (uint32_t p = 0; p < query.summary->parameter_count && split_ok; ++p) {
                    if (query.summary->shapes[p] == NULL) continue;
                    if (p >= TA_MAX_PARAMETERS || p >= forward->argument_count) {
                        split_ok = false;
                        break;
                    }
                    uint8_t source_parameter = forward->source_parameter[p];
                    if (source_parameter == 0xFF || source_parameter >= current->source_parameter_count) {
                        split_ok = false;
                        break;
                    }
                    split_ok = current->record_shapes[source_parameter] != NULL &&
                        ta_spec_shape_equal(current->record_shapes[source_parameter], query.summary->shapes[p]);
                }
                if (!split_ok) query.summary = NULL;
            }
            const ta_spec_result_summary *forward_result = NULL;
            if (current->result.count > 1 &&
                ta_spec_result_is_return_call(closure->context, current->source, forward->call)) {
                ta_spec_result_summary *target_result = NULL;
                if (!ta_spec_result_get(closure->context, forward->target, &target_result)) {
                    closure->failed = true;
                    return;
                }
                if (target_result != NULL && target_result->count == current->result.count) {
                    bool same = true;
                    for (uint32_t at = 0; at < target_result->count; ++at)
                        if (target_result->types[at] != current->result.types[at]) {
                            same = false;
                            break;
                        }
                    if (same) {
                        if (!ta_spec_result_layout(closure->context, target_result, forward->target)) {
                            closure->failed = true;
                            return;
                        }
                        forward_result = target_result;
                    }
                }
            }
            ta_specialization_variant consumer;
            if (!ta_spec_build_wanted(&(ta_spec_variant_request){.program = closure->program,
                    .target = forward->target, .summary = query.summary, .callbacks = &callback_edge,
                    .result = forward_result}, &consumer)) continue;
            ta_spec_dependency located = ta_spec_closure_dependency(closure, &consumer);
            if (closure->overflow) return;
            if (!ta_spec_closure_link_forward(closure, &(ta_spec_closure_forward){
                    .owner = frame->variant, .call = forward->call, .target = forward->target,
                    .index = located.index, .definition = located.definition})) {
                closure->failed = true;
                return;
            }
            if (!located.added) continue;
            if (!ta_spec_closure_frame_init(closure, closure->count - 1, &stack[depth])) {
                closure->failed = true;
                return;
            }
            ++depth;
        }
    }
}

/* Create every variant of a dependency closure, or roll back all of them: a failed creation
 * must neither leave a partial cycle published nor let its cost escape accounting. */
static bool ta_spec_closure_create(ta_program *program, ta_spec_closure *closure)
{
    uint32_t old_functions = program->function_count;
    uint32_t old_variants = program->specializations != NULL ? program->specializations->variant_count : 0;
    uint32_t old_arity = program->arity;
    for (uint32_t k = closure->count; k-- > 0;) {
        ta_specialization_variant *created = ta_spec_create_variant(program, &closure->variants[k]);
        if (created != NULL) {
            closure->variants[k].definition = created->definition;
            continue;
        }
        for (uint32_t at = k + 1; at < closure->count; ++at) {
            const ta_specialization_variant *created_variant = &closure->variants[at];
            for (uint32_t c = 0; c < created_variant->callback_count; ++c) {
                ta_callback_specialization *callback = &created_variant->callbacks[c];
                if (callback->callback_entry >= old_functions && callback->callback_entry < program->function_count)
                    callback->callback_entry = 0;
            }
        }
        program->function_count = old_functions;
        if (program->specializations != NULL) program->specializations->variant_count = old_variants;
        program->arity = old_arity;
        return false;
    }
    return true;
}

/* Resolve the closure's dependency links into definitions and attach them to the created
 * variants, so lowering and scheduling read the carried identities instead of rescanning. */
static bool ta_spec_closure_finalize(ta_program *program, const ta_spec_closure *closure)
{
    uint32_t forward_counts[TA_SPEC_VARIANTS_MAX] = {0};
    for (uint32_t at = 0; at < closure->forward_link_count; ++at) {
        uint32_t owner = closure->forward_links[at].owner;
        if (owner >= closure->count) return false;
        ++forward_counts[owner];
    }
    uint32_t forward_at[TA_SPEC_VARIANTS_MAX] = {0};
    for (uint32_t at = 0; at < closure->count; ++at) {
        uint32_t definition = closure->variants[at].definition;
        if (definition >= program->function_count) return false;
        ta_specialization_variant *variant = ta_spec_variant_at(program, definition);
        if (variant == NULL) return false;
        variant->forwarding = NULL;
        variant->forwarding_count = 0;
        variant->callback_only = UINT32_MAX;
        if (forward_counts[at] == 0) continue;
        variant->forwarding = ta_allocate(program->scratch,
            (size_t)forward_counts[at] * sizeof *variant->forwarding, _Alignof(ta_specialization_forward));
        if (variant->forwarding == NULL) return false;
        variant->forwarding_count = forward_counts[at];
    }
    for (uint32_t at = 0; at < closure->forward_link_count; ++at) {
        const ta_spec_closure_forward *link = &closure->forward_links[at];
        uint32_t definition = link->definition;
        if (definition == UINT32_MAX) {
            if (link->index >= closure->count) return false;
            definition = closure->variants[link->index].definition;
        }
        if (definition >= program->function_count) return false;
        ta_specialization_variant *owner = ta_spec_variant_at(program, closure->variants[link->owner].definition);
        if (owner == NULL || owner->forwarding == NULL || forward_at[link->owner] >= owner->forwarding_count)
            return false;
        owner->forwarding[forward_at[link->owner]++] = (ta_specialization_forward){
            .call = link->call, .target = link->target, .definition = definition};
    }
    for (uint32_t at = 0; at < closure->callback_link_count; ++at) {
        const ta_spec_closure_callback_only *link = &closure->callback_links[at];
        if (link->owner >= closure->count) return false;
        uint32_t definition = link->definition;
        if (definition == UINT32_MAX) {
            if (link->index >= closure->count) return false;
            definition = closure->variants[link->index].definition;
        }
        if (definition >= program->function_count) return false;
        ta_specialization_variant *owner = ta_spec_variant_at(program, closure->variants[link->owner].definition);
        if (owner == NULL) return false;
        owner->callback_only = definition;
    }
    return true;
}

static bool ta_spec_closure_fits(ta_spec_budget_query query, uint32_t *block_cost)
{
    uint32_t needed_total = 0, cost_total = 0;
    for (uint32_t at = 0; at < query.closure->count; ++at) {
        const ta_specialization_variant *wanted = &query.closure->variants[at];
        uint32_t needed = 1u + (uint32_t)wanted->callback_count;
        if (wanted->cost == 0 || wanted->cost > TA_SPEC_VARIANT_COST_MAX ||
            wanted->cost > TA_SPEC_VARIANT_COST_MAX / needed) return false;
        uint32_t block = wanted->cost * needed;
        if (needed > TA_SPEC_VARIANTS_MAX - needed_total) return false;
        if (cost_total > TA_SPEC_VARIANT_COST_MAX - block) return false;
        needed_total += needed;
        cost_total += block;
    }
    if (query.state->variant_count + needed_total > TA_SPEC_VARIANTS_MAX) return false;
    if (query.total_cost > TA_SPEC_VARIANT_COST_MAX - cost_total) return false;
    *block_cost = cost_total;
    return true;
}

bool ta_specialization_plan(ta_compilation *compilation, ta_program *program, const struct ta_tree_unit *unit)
{
    if (compilation == NULL || program == NULL || unit == NULL || program->linked || program->script_entries) return true;
    uint32_t definitions = program->definitions;
    if (definitions == 0 || compilation->source_count == 0) return true;
    ta_spec_context context = {.compilation = compilation, .program = program, .unit = unit};
    ta_callback_target_cache callback_targets = {.unit = unit, .program = program};
    ta_spec_forward_cache forwards = {0};
    ta_callback_edge *callback_edges = NULL;
    if (!ta_callback_plan_edges(&(ta_callback_plan_request){&callback_targets, &callback_edges})) return false;
    ta_callback_edge_index callback_index = {0};
    if (!ta_callback_edge_index_build(&context, callback_edges, &callback_index)) return false;
    ta_spec_summary_cache summaries = {0};
    if (!ta_spec_analyze_summaries(&context, &summaries)) return false;
    ta_spec_result_cache results = {0};
    context.results = &results;
    ta_spec_selection selection = {0};
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_source_facts *facts = s < program->source_capacity ? program->sources[s] : NULL;
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t c = 0; c < resolved->call_count; ++c) {
            ta_spec_candidate candidate;
            ta_spec_edge_outcome outcome = ta_spec_edge_wanted(&(ta_spec_edge_query){&context, resolved,
                &summaries, &callback_index, s, c}, &candidate);
            if (outcome == TA_SPEC_EDGE_FAILED) return false;
            if (outcome != TA_SPEC_EDGE_WANTED) continue;
            ta_spec_selection_entry entry = {.source = candidate.wanted.source, .call_source = s,
                .call = c, .cost = candidate.wanted.cost, .key = candidate.wanted.key};
            if (!ta_spec_selection_add(program->scratch, &selection, &entry)) return false;
        }
    }
    if (selection.count == 0) return true;
    ta_spec_selection_sort(&selection);
    ta_spec_selection_view view = {&context, &summaries, &callback_index};
    if (!ta_spec_selection_dedup(&view, &selection)) return false;
    ta_specialization_plans *state = ta_spec_state(program);
    if (state == NULL) return false;
    uint32_t total_cost = 0;
    for (uint32_t at = 0; at < selection.count; ++at) {
        if (state->variant_count >= TA_SPEC_VARIANTS_MAX) break;
        ta_specialization_variant wanted;
        ta_spec_edge_outcome outcome = ta_spec_selection_wanted(&view, &selection.entries[at], &wanted);
        if (outcome == TA_SPEC_EDGE_FAILED) return false;
        if (outcome != TA_SPEC_EDGE_WANTED) continue;
        if (ta_spec_find_variant(program, &wanted) != NULL) continue;
        ta_spec_closure closure = {.context = &context, .summaries = &summaries,
            .callback_index = &callback_index, .callback_targets = &callback_targets,
            .forwards = &forwards, .program = program};
        ta_spec_closure_add(&closure, &wanted);
        if (closure.failed || closure.overflow || closure.count == 0) continue;
        uint32_t block_cost = 0;
        if (!ta_spec_closure_fits((ta_spec_budget_query){&closure, state, total_cost}, &block_cost)) continue;
        if (!ta_spec_closure_create(program, &closure)) continue;
        if (!ta_spec_closure_finalize(program, &closure)) return false;
        total_cost += block_cost;
    }
    if (state->variant_count == 0) return true;
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_source_facts *facts = s < program->source_capacity ? program->sources[s] : NULL;
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t c = 0; c < resolved->call_count; ++c) {
            ta_spec_candidate candidate;
            ta_spec_edge_outcome outcome = ta_spec_edge_wanted(&(ta_spec_edge_query){&context, resolved,
                &summaries, &callback_index, s, c}, &candidate);
            if (outcome == TA_SPEC_EDGE_FAILED) return false;
            if (outcome != TA_SPEC_EDGE_WANTED) continue;
            const ta_specialization_variant *variant = ta_spec_find_variant(program, &candidate.wanted);
            if (variant == NULL) continue;
            ta_call_specialization plan = {0};
            plan.target = candidate.edge.call->definition;
            plan.variant = variant->definition;
            if (variant->callback_count != 0) plan.flags |= TA_SPECIALIZATION_CALLBACK;
            for (uint32_t p = 0; p < TA_MAX_PARAMETERS; ++p)
                if (variant->record_shapes[p] != NULL) {
                    plan.flags |= TA_SPECIALIZATION_RECORD;
                    break;
                }
            if (variant->result.count > 1) {
                plan.flags |= TA_SPECIALIZATION_RESULT;
                plan.result = candidate.result;
            }
            plan.callbacks = variant->callbacks;
            plan.callback_count = variant->callback_count;
            uint32_t plan_id = ta_spec_plan_for(program, &plan);
            if (plan_id == 0) return false;
            if (!ta_spec_assign(&context, &(ta_spec_assignment){.source = s, .call = c,
                    .call_count = resolved->call_count, .plan_id = plan_id})) return false;
        }
    }
    return true;
}

const ta_specialization_variant *ta_specialization_forwarded(const ta_specialization_forward_request *request)
{
    if (request == NULL || request->program == NULL || request->caller == NULL) return NULL;
    const ta_specialization_variant *parent = request->caller->specialization;
    if (parent == NULL || parent->forwarding == NULL) return NULL;
    for (uint32_t at = 0; at < parent->forwarding_count; ++at) {
        const ta_specialization_forward *forward = &parent->forwarding[at];
        if (forward->call != request->call || forward->target != request->target) continue;
        if (forward->definition >= request->program->function_count) return NULL;
        const ta_specialization_variant *variant =
            request->program->functions[forward->definition].specialization;
        return variant != NULL && variant->closure == 0 ? variant : NULL;
    }
    return NULL;
}

const ta_call_specialization *ta_call_specialization_at(const ta_program *program, uint32_t source, uint32_t call)
{
    const ta_specialization_plans *state = program != NULL ? program->specializations : NULL;
    if (state == NULL || state->call_ids == NULL || source >= state->source_count) return NULL;
    const uint32_t *ids = state->call_ids[source];
    if (ids == NULL || call >= state->call_counts[source]) return NULL;
    uint32_t id = ids[call];
    if (id == 0 || id > state->plan_count || state->plans == NULL) return NULL;
    return state->plans[id - 1];
}

const ta_call_specialization *ta_call_specialization_for(const ta_call_specialization_request *request)
{
    if (request == NULL || request->program == NULL) return NULL;
    const ta_call_specialization *plan = ta_call_specialization_at(request->program, request->source, request->call);
    return plan != NULL && plan->target == request->target ? plan : NULL;
}
