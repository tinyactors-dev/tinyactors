#include "compiler-internal.h"
#include "lower-tree.h"

/* Propagates relation facts across linked modules (resolve.c): a call to a function whose callers
 * are all known across the program, and that another source defines, joins its arguments into
 * that function's parameters; a change queues the sources that depend on it (callees through
 * their parameters, callers through their results) and refreshes their member predictions. The
 * worklist is bounded; past its work budget every linked fact becomes anything. Call after
 * member-call linking, before lowering. */
bool ta_link_relations(const ta_tree_unit *unit, ta_program *program);

/* The block comes from the arena's top, below every earlier one: restoring
 * an emission lowers the arena's used bytes, never its top, so a table
 * grown inside a speculative emission keeps its block. The old block stays
 * until the compilation ends; doubling bounds what the copies leave. */
void *ta_take_top(ta_arena *arena, size_t bytes)
{
    size_t room = arena->capacity - arena->used;
    if (bytes > room) return NULL;
    size_t padding = (size_t)((uintptr_t)(arena->data + arena->capacity - bytes) & 7u);
    if (padding > room - bytes) return NULL;
    arena->capacity -= bytes + padding;
    return arena->data + arena->capacity;
}

void *ta_grow_table(ta_arena *arena, ta_bytes old, size_t bytes)
{
    if (bytes < old.length) return NULL;
    uint8_t *block = ta_take_top(arena, bytes);
    if (block == NULL) return NULL;
    if (old.length) ta_copy(block, old.data, old.length);
    ta_zero(block + old.length, bytes - old.length);
    return block;
}

typedef struct { const void *table; size_t entry; uint32_t used, count; } ta_table_growth;

/* One table of entry-sized entries, grown from used to count entries. */
static void *ta_grow_entries(ta_arena *arena, ta_table_growth growth)
{
    if (growth.count > SIZE_MAX / growth.entry) return NULL;
    return ta_grow_table(arena, (ta_bytes){growth.table, (size_t)growth.used * growth.entry},
                         (size_t)growth.count * growth.entry);
}

static uint32_t ta_doubled(uint32_t capacity, uint32_t count)
{
    uint32_t grown = capacity < 8 ? 8 : capacity;
    while (grown < count && grown <= UINT32_MAX / 2) grown *= 2;
    return grown < count ? count : grown;
}

bool ta_reserve_functions(ta_program *program, uint32_t count)
{
    if (count <= program->function_capacity) return true;
    uint32_t used = program->function_capacity, capacity = ta_doubled(used, count);
    ta_arena *arena = program->scratch;
    ta_function *functions = ta_grow_entries(arena, (ta_table_growth){program->functions, sizeof *functions, used, capacity});
    if (!functions) return false;
    program->functions = functions;
    program->function_capacity = capacity;
    return true;
}

bool ta_reserve_imports(ta_program *program, uint32_t count)
{
    if (count <= program->import_capacity) return true;
    uint32_t capacity = ta_doubled(program->import_capacity, count);
    ta_import *imports = ta_grow_entries(program->scratch,
        (ta_table_growth){program->imports, sizeof *imports, program->import_capacity, capacity});
    if (!imports) return false;
    program->imports = imports;
    program->import_capacity = capacity;
    return true;
}

bool ta_reserve_closures(ta_program *program, uint32_t count)
{
    if (count <= program->closure_capacity) return true;
    uint32_t capacity = ta_doubled(program->closure_capacity, count);
    ta_lexical **closures = ta_grow_entries(program->scratch,
        (ta_table_growth){program->closures, sizeof *closures, program->closure_capacity, capacity});
    if (!closures) return false;
    program->closures = closures;
    program->closure_capacity = capacity;
    return true;
}

/* Room for count sources: the request's, the host module, namespace
 * modules, resolved imports, and the visitors' slot past the last. */
bool ta_reserve_sources(ta_compilation *compilation, ta_program *program, uint32_t count)
{
    if (count <= program->source_capacity) return true;
    ta_arena *arena = &compilation->arena;
    uint32_t used = program->source_capacity, capacity = ta_doubled(used, count);
    ta_source_facts *facts = ta_grow_table(arena, (ta_bytes){0}, (size_t)(capacity - used) * sizeof *facts);
    ta_tinyscript_source *sources = ta_grow_entries(arena, (ta_table_growth){compilation->sources, sizeof *sources, used, capacity});
    ta_source_facts **scanned = ta_grow_entries(arena, (ta_table_growth){program->sources, sizeof *scanned, used, capacity});
    ta_module_plan *plans = ta_grow_entries(arena, (ta_table_growth){program->plans, sizeof *plans, used, capacity});
    uint32_t *modules = ta_grow_entries(arena, (ta_table_growth){program->modules, sizeof *modules, used, capacity});
    bool *wanted = ta_grow_entries(arena, (ta_table_growth){program->wanted, sizeof *wanted, used, capacity});
    uint32_t *namespace_module = ta_grow_entries(arena, (ta_table_growth){program->namespace_module, sizeof(uint32_t), used, capacity});
    uint32_t *namespace_target = ta_grow_entries(arena, (ta_table_growth){program->namespace_target, sizeof(uint32_t), used, capacity});
    if (!facts || !sources || !scanned || !plans || !modules || !wanted || !namespace_module || !namespace_target) return false;
    for (uint32_t index = used; index < capacity; ++index) scanned[index] = &facts[index - used];
    compilation->sources = sources;
    program->sources = scanned;
    program->plans = plans;
    program->modules = modules;
    program->wanted = wanted;
    program->namespace_module = namespace_module;
    program->namespace_target = namespace_target;
    program->source_capacity = capacity;
    return true;
}

/* Once the closures are known: a mark per definition and closure for
 * taking its address, and the table slots its generic entry may take. */
static bool ta_size_definitions(ta_program *program)
{
    uint32_t definitions = program->definitions + program->closure_count;
    program->addressed = ta_allocate(program->scratch, (size_t)definitions + 1, _Alignof(bool));
    program->table_functions = ta_allocate(program->scratch,
        ((size_t)definitions + TA_FIRST_GUEST_SLOT) * sizeof(uint32_t), _Alignof(uint32_t));
    if (!program->addressed || !program->table_functions) return false;
    ta_zero(program->addressed, (size_t)definitions + 1);
    ta_zero(program->table_functions, ((size_t)definitions + TA_FIRST_GUEST_SLOT) * sizeof(uint32_t));
    return ta_reserve_functions(program, program->function_count);
}

/* A transient, compact source graph. Subtrees occupy [index, after), so the walk and
 * evaluation need neither recursive C calls nor a retained IR for every function. */
typedef struct {
    uint32_t start, end, after, parent, owner;
    uint16_t symbol, field;
    uint8_t value;
    bool exits;
} ta_summary_node;

typedef struct {
    const ta_resolved_source *resolved;
    uint32_t *definitions, *targets;
    uint8_t *bindings;
    bool *called;
    ta_summary_node *nodes;
    ta_bytes text;
    uint32_t count;
} ta_summary_source;

/* Optional optimization budgets, not source limits. Admit whole cost buckets from
 * smallest to largest, so a large dependency cannot crowd out a small caller and
 * admission does not depend on source order. Unadmitted sources are unknown boundaries. */
enum { TA_SUMMARY_BYTES = 131072, TA_SUMMARY_NODES = 32768, TA_SUMMARY_ROUNDS = 64,
    TA_SUMMARY_MEMORY = 8388608, TA_SUMMARY_SOURCES = 4096, TA_SUMMARY_BUCKETS = 24 };

typedef struct { size_t memory, bytes; uint32_t nodes, bucket; } ta_summary_budget;

static ta_summary_budget ta_summary_cost(const ta_tree_unit *unit, const ta_program *program, uint32_t source)
{
    const ta_source_facts *facts = program->sources[source];
    size_t bytes = unit->compilation->sources[source].text.length;
    ta_summary_budget cost = {0};
    if (!facts->tree_facts || bytes > TA_SUMMARY_BYTES) return cost;
    const ta_resolved_source *resolved = &facts->tree_facts->resolved;
    if (resolved->function_count > TA_SUMMARY_NODES || resolved->binding_count > TA_SUMMARY_NODES ||
        resolved->call_count > TA_SUMMARY_NODES || resolved->reference_count > TA_SUMMARY_NODES) return cost;
    if (resolved->node_count > TA_SUMMARY_NODES) return cost;
    cost.nodes = resolved->node_count;
    cost.bytes = bytes;
    cost.memory = (size_t)cost.nodes * sizeof(ta_summary_node) + bytes +
        ((size_t)resolved->function_count + 4) * (sizeof(ta_function_summary) + 2 * sizeof(uint32_t)) +
        ((size_t)resolved->binding_count + 1) * (sizeof(uint32_t) + 1) +
        (size_t)resolved->call_count + 64;
    if (cost.memory > TA_SUMMARY_MEMORY) return (ta_summary_budget){0};
    size_t rounded = 1;
    while (rounded < cost.memory) { rounded *= 2; ++cost.bucket; }
    return cost;
}

typedef struct {
    ta_program *program;
    ta_summary_source *source;
    ta_bytes text;
    ta_summary_node *nodes;
    bool changed;
} ta_summary_walk;

static bool ta_summary_scalar(uint8_t type)
{
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_STRING;
}

static uint8_t ta_summary_join(uint8_t left, uint8_t right)
{
    return left == 0 ? right : right == 0 || left == right ? left : TA_DYNAMIC;
}

static void ta_summary_add(ta_summary_walk *walk, uint8_t *destination, uint8_t value)
{
    uint8_t joined = ta_summary_join(*destination, value);
    if (joined != *destination) walk->changed = true;
    *destination = joined;
}

static uint32_t ta_summary_child(const ta_summary_walk *walk, uint32_t index, uint16_t field)
{
    const ta_summary_node *nodes = walk->nodes;
    for (uint32_t child = index + 1; child < nodes[index].after; child = nodes[child].after)
        if (nodes[child].field == field) return child;
    return UINT32_MAX;
}

static uint32_t ta_summary_reference(const ta_summary_walk *walk, uint32_t start)
{
    const ta_resolved_source *resolved = walk->source->resolved;
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
        sizeof *resolved->references}, start);
    return reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
}

static uint8_t ta_summary_read(const ta_summary_walk *walk, uint32_t binding)
{
    const ta_resolved_source *resolved = walk->source->resolved;
    if (binding == TA_RESOLVE_NONE) return TA_DYNAMIC;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->assigned || entry->captured || entry->pattern || entry->redeclared) return TA_DYNAMIC;
    uint32_t function = resolved->scopes[entry->scope].function;
    uint32_t definition = function == TA_RESOLVE_NONE ? UINT32_MAX : walk->source->definitions[function];
    if (entry->kind == TA_BIND_PARAMETER && definition != UINT32_MAX) {
        const ta_function *owner = &walk->program->functions[definition];
        for (uint32_t p = 0; p < owner->parameter_count; ++p)
            if (ta_resolve_same_name(entry->name, owner->parameters[p])) {
                uint8_t type = owner->summary->parameters[p];
                /* A declaration is not a source proof, and a mismatching call does not
                 * change its representation or become a new declared contract. */
                return !(owner->inferred_parameters & (1u << p)) && type != owner->parameter_types[p] ? TA_DYNAMIC : type;
            }
    }
    /* Only immutable function-local initializers: module evaluation order and temporal
     * dead zones are not a scalar proof, nor is a var's eventual initializer. */
    return entry->kind == TA_BIND_CONST && function != TA_RESOLVE_NONE ? walk->source->bindings[binding] : TA_DYNAMIC;
}

static uint32_t ta_summary_call_target(const ta_summary_walk *walk, uint32_t start, uint32_t tails)
{
    const ta_resolved_source *resolved = walk->source->resolved;
    uint32_t call = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count,
        sizeof *resolved->calls}, start);
    /* new gives the object it makes, not the callee's result; an optional call of a binding that
     * names a function for good always calls it (ta_resolved_flow.call_target). */
    if (call == TA_RESOLVE_NONE || resolved->calls[call].construct) return UINT32_MAX;
    const ta_resolved_call *edge = &resolved->calls[call];
    if (tails != edge->end - edge->first + 1) return UINT32_MAX;
    walk->source->called[call] = true;
    if (edge->first != edge->end) return edge->definition;
    uint32_t binding = resolved->flow.call_target[call];
    return binding == TA_RESOLVE_NONE ? UINT32_MAX : walk->source->targets[binding];
}

static uint8_t ta_summary_call(ta_summary_walk *walk, uint32_t index)
{
    ta_summary_node *nodes = walk->nodes;
    uint32_t arguments = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_arguments);
    uint32_t tails = 0;
    bool chained = false;
    if (nodes[index].symbol == TA_GRAMMAR_member_or_call) {
        for (uint32_t child = index + 1; child < nodes[index].after; child = nodes[child].after)
            if (nodes[child].symbol == TA_GRAMMAR_call_tail) {
                /* The resolved edge ends at the first call. Later tails consume its result. */
                if (arguments != UINT32_MAX) { chained = true; break; }
                ++tails;
                arguments = ta_summary_child(walk, child, TA_GRAMMAR_FIELD_arguments);
            }
        if (tails == 0) {
            uint32_t head = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_head);
            return head == UINT32_MAX ? TA_DYNAMIC : nodes[head].value;
        }
    }
    if (arguments == UINT32_MAX) return TA_DYNAMIC;
    uint32_t target = ta_summary_call_target(walk, nodes[index].start, tails);
    if (target == UINT32_MAX || !walk->program->functions[target].summary) return TA_DYNAMIC;
    ta_function *callee = &walk->program->functions[target];
    uint32_t ordinal = 0;
    for (uint32_t child = arguments + 1; child < nodes[arguments].after; child = nodes[child].after) {
        ta_grammar_symbol symbol = (ta_grammar_symbol)nodes[child].symbol;
        if (symbol == TA_GRAMMAR_spread_element) break;
        if (ta_trivia_symbol(symbol) || nodes[child].end == nodes[child].start) continue;
        ta_bytes text = {walk->text.data + nodes[child].start, nodes[child].end - nodes[child].start};
        if (ta_equal(text, ta_text("(")) || ta_equal(text, ta_text(")")) || ta_equal(text, ta_text(","))) continue;
        if (ordinal < callee->parameter_count)
            ta_summary_add(walk, &callee->summary->parameters[ordinal], nodes[child].value);
        ++ordinal;
    }
    /* Only missing arguments and the suffix starting at a spread have unknown values. */
    for (uint32_t p = ordinal; p < callee->parameter_count; ++p)
        ta_summary_add(walk, &callee->summary->parameters[p], TA_DYNAMIC);
    return chained ? TA_DYNAMIC : callee->summary->result;
}

/* A bitwise operator converts both operands to i32 and returns a Number (unless an operand is a
 * BigInt, which the summary never proves as a scalar). */
static bool ta_summary_bitwise(ta_bytes operation)
{
    return ta_equal(operation, ta_text("&")) || ta_equal(operation, ta_text("|")) ||
        ta_equal(operation, ta_text("^")) || ta_equal(operation, ta_text("<<")) ||
        ta_equal(operation, ta_text(">>")) || ta_equal(operation, ta_text(">>>"));
}

static uint8_t ta_summary_binary(ta_summary_walk *walk, uint32_t index)
{
    const ta_summary_node *nodes = walk->nodes;
    uint8_t value = 0;
    ta_bytes operation = {0};
    for (uint32_t child = index + 1; child < nodes[index].after; child = nodes[child].after) {
        uint16_t field = nodes[child].field;
        if (field == TA_GRAMMAR_FIELD_operator) {
            operation = (ta_bytes){walk->text.data + nodes[child].start, nodes[child].end - nodes[child].start};
        } else if (field == TA_GRAMMAR_FIELD_left) value = nodes[child].value;
        else if (field == TA_GRAMMAR_FIELD_right) {
            uint8_t right = nodes[child].value;
            if (ta_equal(operation, ta_text("===")) || ta_equal(operation, ta_text("!==")) ||
                ta_equal(operation, ta_text("==")) || ta_equal(operation, ta_text("!=")) ||
                ta_equal(operation, ta_text("<")) || ta_equal(operation, ta_text(">")) ||
                ta_equal(operation, ta_text("<=")) || ta_equal(operation, ta_text(">=")) ||
                ta_equal(operation, ta_text("in")) || ta_equal(operation, ta_text("instanceof"))) value = TA_BOOLEAN;
            else if (ta_equal(operation, ta_text("&&")) || ta_equal(operation, ta_text("||")) || ta_equal(operation, ta_text("??")))
                value = ta_summary_join(value, right);
            else if (value == TA_DYNAMIC || right == TA_DYNAMIC) value = TA_DYNAMIC;
            else if (value == 0 || right == 0) value = 0;
            else if (ta_equal(operation, ta_text("+")) && value == TA_STRING && right == TA_STRING) value = TA_STRING;
            else if (ta_summary_bitwise(operation)) value = TA_NUMBER;
            else value = value == TA_NUMBER && right == TA_NUMBER ? TA_NUMBER : TA_DYNAMIC;
        }
    }
    return value;
}

/* Unknown syntax contributes top, never a guessed numeric representation. Operators
 * with coercion or BigInt alternatives prove Number only from two proven Numbers. */
static uint8_t ta_summary_value(ta_summary_walk *walk, uint32_t index)
{
    ta_summary_node *nodes = walk->nodes, *node = &nodes[index];
    switch (node->symbol) {
    case TA_GRAMMAR_number: {
        ta_bytes text = {walk->text.data + node->start, node->end - node->start};
        return text.length && text.data[text.length - 1] == 'n' ? TA_DYNAMIC : TA_NUMBER;
    }
    case TA_GRAMMAR_kw_true: case TA_GRAMMAR_kw_false: return TA_BOOLEAN;
    case TA_GRAMMAR_string: return TA_STRING;
    case TA_GRAMMAR_identifier: return ta_summary_read(walk, ta_summary_reference(walk, node->start));
    case TA_GRAMMAR_call_expression: case TA_GRAMMAR_member_or_call: return ta_summary_call(walk, index);
    case TA_GRAMMAR_parenthesized_expression: case TA_GRAMMAR_expression_sequence: {
        uint8_t value = TA_DYNAMIC;
        for (uint32_t child = index + 1; child < node->after; child = nodes[child].after) {
            ta_grammar_symbol symbol = (ta_grammar_symbol)nodes[child].symbol;
            if (!ta_trivia_symbol(symbol) && symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS &&
                symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_COMMA) value = nodes[child].value;
        }
        return value;
    }
    case TA_GRAMMAR_additive_expression: case TA_GRAMMAR_multiplicative_expression:
    case TA_GRAMMAR_exponent_expression: case TA_GRAMMAR_shift_expression:
    case TA_GRAMMAR_relational_expression: case TA_GRAMMAR_equality_expression:
    case TA_GRAMMAR_bitwise_and_expression: case TA_GRAMMAR_bitwise_or_expression:
    case TA_GRAMMAR_bitwise_xor_expression: case TA_GRAMMAR_logical_and_expression:
    case TA_GRAMMAR_logical_or_expression: case TA_GRAMMAR_nullish_expression:
        return ta_summary_binary(walk, index);
    case TA_GRAMMAR_assignment_expression: {
        uint32_t left = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_left);
        return left == UINT32_MAX || ta_summary_child(walk, index, TA_GRAMMAR_FIELD_operator) != UINT32_MAX ?
            TA_DYNAMIC : nodes[left].value;
    }
    case TA_GRAMMAR_ternary_expression: {
        uint32_t yes = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_consequence);
        uint32_t no = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_alternative);
        if (yes != UINT32_MAX && no != UINT32_MAX) return ta_summary_join(nodes[yes].value, nodes[no].value);
        uint32_t condition = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_condition);
        return condition == UINT32_MAX ? TA_DYNAMIC : nodes[condition].value;
    }
    default: return TA_DYNAMIC;
    }
}

static void ta_summary_evaluate(ta_summary_walk *walk, uint32_t count)
{
    ta_summary_node *nodes = walk->nodes;
    const ta_resolved_source *resolved = walk->source->resolved;
    while (count != 0) {
        uint32_t index = --count;
        ta_summary_node *node = &nodes[index];
        node->exits = false;
        node->value = ta_summary_value(walk, index);
        ta_function *function = node->owner == UINT32_MAX ? NULL : &walk->program->functions[node->owner];
        if (node->symbol == TA_GRAMMAR_return_statement) {
            uint8_t value = TA_DYNAMIC;
            for (uint32_t child = index + 1; child < node->after; child = nodes[child].after) {
                ta_bytes text = {walk->text.data + nodes[child].start, nodes[child].end - nodes[child].start};
                if (!ta_equal(text, ta_text("return")) && !ta_equal(text, ta_text(";")) &&
                    !ta_trivia_symbol((ta_grammar_symbol)nodes[child].symbol)) value = nodes[child].value;
            }
            if (function) ta_summary_add(walk, &function->summary->result, value);
            node->exits = true;
        } else if (node->symbol == TA_GRAMMAR_throw_statement) node->exits = true;
        else if (node->symbol == TA_GRAMMAR_statement_block || node->symbol == TA_GRAMMAR_else_clause) {
            for (uint32_t child = index + 1; child < node->after; child = nodes[child].after)
                node->exits = node->exits || nodes[child].exits;
        } else if (node->symbol == TA_GRAMMAR_if_statement) {
            uint32_t yes = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_consequence);
            uint32_t no = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_alternative);
            node->exits = yes != UINT32_MAX && no != UINT32_MAX && nodes[yes].exits && nodes[no].exits;
        } else if (node->symbol == TA_GRAMMAR_variable_declarator) {
            uint32_t name = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_name);
            uint32_t value = ta_summary_child(walk, index, TA_GRAMMAR_FIELD_value);
            if (name != UINT32_MAX && value != UINT32_MAX && nodes[name].symbol == TA_GRAMMAR_identifier) {
                uint32_t binding = ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count,
                    sizeof *resolved->bindings}, nodes[name].start);
                if (binding != TA_RESOLVE_NONE) ta_summary_add(walk, &walk->source->bindings[binding], nodes[value].value);
            }
        }
        if (function && node->start == function->body &&
            (node->symbol == TA_GRAMMAR_statement_block || node->field == TA_GRAMMAR_FIELD_body)) {
            if (node->symbol != TA_GRAMMAR_statement_block) ta_summary_add(walk, &function->summary->result, node->value);
            else if (!node->exits) ta_summary_add(walk, &function->summary->result, TA_DYNAMIC);
        }
    }
}

/* Materialize each source once; the global graph has a strict node budget. All of it
 * is returned before lowering, whether analysis succeeds or conservatively opts out. */
static bool ta_summary_scan(const ta_tree_unit *unit, ta_summary_walk *walk, uint32_t source)
{
    if (!ta_tree_hold(unit, source)) return false;
    const ta_tree_source *tree = ta_tree_held(unit);
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    uint32_t count = walk->source->resolved->node_count;
    ta_arena *arena = walk->program->scratch;
    walk->nodes = ta_allocate(arena, (size_t)count * sizeof *walk->nodes, _Alignof(ta_summary_node));
    if (!walk->nodes) return false;
    walk->text = tree->text;
    ta_summary_node *nodes = walk->nodes;
    tinyparse_tree_cursor_init(&storage, tree->syntax.tree);
    uint32_t index = 0, parent = UINT32_MAX;
    for (;;) {
        if (index == count) return false;
        uint32_t start = tinyparse_tree_cursor_start_byte(cursor);
        uint16_t symbol = (uint16_t)ta_symbol(&tree->syntax, cursor);
        uint32_t owner = parent == UINT32_MAX ? UINT32_MAX : nodes[parent].owner;
        const ta_resolved_source *resolved = walk->source->resolved;
        uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
            sizeof *resolved->functions}, start);
        if (own != TA_RESOLVE_NONE && resolved->functions[own].symbol == symbol) owner = walk->source->definitions[own];
        uint32_t current = index++;
        nodes[current] = (ta_summary_node){.start = start, .end = tinyparse_tree_cursor_end_byte(cursor),
            .parent = parent, .owner = owner, .symbol = symbol, .field = (uint16_t)ta_field(&tree->syntax, cursor)};
        if (!ta_erased_node(&tree->syntax, &storage) && tinyparse_tree_cursor_goto_first_child(cursor)) { parent = current; continue; }
        for (;;) {
            nodes[current].after = index;
            if (tinyparse_tree_cursor_goto_next_sibling(cursor)) break;
            if (!tinyparse_tree_cursor_goto_parent(cursor)) goto flattened;
            current = parent;
            parent = nodes[current].parent;
        }
    }
flattened:
    if (index != count) return false;
    walk->source->nodes = walk->nodes;
    walk->source->count = count;
    walk->source->text = walk->text;
    return true;
}

/* Only host and namespace consumers see a whole export surface. Follow star exports from
 * those surfaces. Named exports and imports resolve to individual functions below. */
bool *ta_export_surfaces(const ta_compilation *compilation, const ta_program *program, bool include_namespaces)
{
    uint32_t count = compilation->source_count;
    bool *reached = ta_allocate(program->scratch, (size_t)count + 1, 1);
    if (!reached) return NULL;
    ta_zero(reached, (size_t)count + 1);
    reached[compilation->request->entry_source] = true;
    if (include_namespaces) {
        bool every = program->computed_imports || program->eval_imports || program->computed_defers;
        for (uint32_t s = 0; s < count; ++s) {
            if (every || (program->namespace_module && program->namespace_module[s])) reached[s] = true;
            if (program->plans && program->plans[s].deferred && program->plans[s].deferred <= count) reached[program->plans[s].deferred - 1] = true;
        }
    }
    bool changed;
    do {
        changed = false;
        for (const ta_export_entry *e = program->exports; e; e = e->next) {
            if (e->type || e->name.length || e->target >= count || !reached[e->source] || reached[e->target]) continue;
            reached[e->target] = true;
            changed = true;
        }
    } while (changed);
    return reached;
}

typedef struct {
    const ta_program *program;
    const ta_resolved_source *resolved;
    const ta_resolved_call *edge;
    uint32_t source;
} ta_link_owner_request;

/* The physical code owner of a resolved function node: its definition index, or the code index of
 * the first closure its node makes. */
static uint32_t ta_link_function_owner(const ta_program *program, const ta_resolved_source *resolved,
                                       uint32_t function)
{
    if (function >= resolved->function_count) return UINT32_MAX;
    const ta_resolved_function *entry = &resolved->functions[function];
    for (uint32_t at = 0; at < entry->closure_count; ++at) {
        const ta_resolved_closure *link = &resolved->function_closures[entry->closure_first + at];
        if (link->closure == 0) return link->owner;
    }
    for (uint32_t at = 0; at < entry->closure_count; ++at) {
        const ta_resolved_closure *link = &resolved->function_closures[entry->closure_first + at];
        if (link->closure != 0) return program->definitions + link->closure - 1;
    }
    return UINT32_MAX;
}

/* The physical code owner that evaluates a source's top-level code. */
static uint32_t ta_link_top_owner(const ta_program *program, uint32_t source)
{
    if (ta_script_source(program, source)) {
        for (uint32_t index = 0; index < program->definitions; ++index) {
            const ta_function *function = &program->functions[index];
            if (function->script && function->source == source && !function->declarations_only) return index;
        }
        return UINT32_MAX;
    }
    if (program->plans != NULL) {
        const ta_module_plan *plan = &program->plans[source];
        if (plan->evaluated) {
            uint32_t one_based = plan->steps ? plan->steps : plan->evaluator;
            if (one_based != 0) return one_based - 1;
        }
    }
    uint32_t steps = ta_module_steps(program);
    return steps != 0 ? steps - 1 : UINT32_MAX;
}

static uint32_t ta_link_call_owner(const ta_link_owner_request *request)
{
    const ta_resolved_call *edge = request->edge;
    if (edge->function != TA_RESOLVE_NONE && edge->function < request->resolved->function_count)
        return ta_link_function_owner(request->program, request->resolved, edge->function);
    return ta_link_top_owner(request->program, request->source);
}

/* The callback expression's closure for the owner that evaluates the call. A node with closures of
 * several owners selects the matching owner; one closure is used regardless. */
static uint32_t ta_link_callback_closure(const ta_resolved_source *resolved,
                                         const ta_resolved_callback_argument *entry, uint32_t owner)
{
    if (entry->function >= resolved->function_count) return 0;
    const ta_resolved_function *function = &resolved->functions[entry->function];
    uint32_t only = 0, count = 0;
    for (uint32_t at = 0; at < function->closure_count; ++at) {
        const ta_resolved_closure *link = &resolved->function_closures[function->closure_first + at];
        if (link->closure == 0) continue;
        only = link->closure;
        ++count;
        if (owner != UINT32_MAX && link->owner == owner) return link->closure;
    }
    return count == 1 ? only : 0;
}

/* Fill each resolved call's canonical definition and each inline callback argument's target formal
 * binding and closure id, once module linking and closure inventory are final. Member calls keep
 * the target ta_link_member_calls wrote; every resolved call starts TA_RESOLVE_NONE. */
static void ta_link_call_identities(const ta_compilation *compilation, ta_program *program)
{
    uint32_t source_count = compilation->source_count;
    for (uint32_t s = 0; s < source_count; ++s) {
        ta_source_facts *facts = program->sources[s];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            ta_resolved_call *edge = &resolved->calls[call];
            if (edge->tagged || edge->direct_eval) {
                edge->definition = TA_RESOLVE_NONE;
            } else if (edge->first == edge->end) {
                uint32_t definition = TA_RESOLVE_NONE;
                if (resolved->flow.call_target != NULL) {
                    uint32_t binding = resolved->flow.call_target[call];
                    if (binding != TA_RESOLVE_NONE)
                        definition = ta_callable_definition((ta_callable_source){program, s, resolved}, binding);
                }
                edge->definition = definition;
            }
            uint32_t definition = edge->definition;
            if (edge->callback_count == 0) continue;
            const ta_function *target = definition < program->function_count ? &program->functions[definition] : NULL;
            uint32_t target_source = target != NULL && target->source < source_count ? target->source : UINT32_MAX;
            ta_resolved_source *target_resolved = target_source != UINT32_MAX && program->sources[target_source] != NULL &&
                program->sources[target_source]->tree_facts != NULL ?
                &program->sources[target_source]->tree_facts->resolved : NULL;
            uint32_t target_function = TA_RESOLVE_NONE;
            if (target != NULL && target_resolved != NULL)
                target_function = ta_resolve_find((ta_resolve_table){target_resolved->functions, target_resolved->function_count,
                    sizeof *target_resolved->functions}, target->text_start);
            uint32_t owner = ta_link_call_owner(&(ta_link_owner_request){program, resolved, edge, s});
            for (uint32_t at = 0; at < edge->callback_count; ++at) {
                ta_resolved_callback_argument *entry = &resolved->callback_arguments[edge->callback_first + at];
                entry->formal_binding = TA_RESOLVE_NONE;
                if (target_resolved != NULL && target_function != TA_RESOLVE_NONE &&
                    target_resolved->relations.parameter_first != NULL && target_resolved->relations.parameter_count != NULL &&
                    target_resolved->relations.parameters != NULL &&
                    entry->formal < target_resolved->relations.parameter_count[target_function]) {
                    uint32_t binding = target_resolved->relations.parameters[
                        target_resolved->relations.parameter_first[target_function] + entry->formal];
                    if (binding != TA_RESOLVE_NONE) entry->formal_binding = binding;
                }
                entry->closure = entry->function == TA_RESOLVE_NONE ? 0 :
                    ta_link_callback_closure(resolved, entry, owner);
            }
        }
    }
}

bool ta_analyze_functions(const ta_tree_unit *unit, ta_program *program)
{
    ta_compilation *compilation = unit->compilation;
    ta_link_member_calls(compilation, program);
    ta_link_call_identities(compilation, program);
    if (!ta_link_relations(unit, program)) return false;
    ta_arena *arena = program->scratch;
    uint32_t count = program->function_count;
    if (program->script_entries || program->linked || compilation->source_count > TA_SUMMARY_SOURCES) return true;
    size_t original = arena->used;
    ta_summary_budget buckets[TA_SUMMARY_BUCKETS] = {0};
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_summary_budget cost = ta_summary_cost(unit, program, s);
        if (!cost.memory) continue;
        ta_summary_budget *bucket = &buckets[cost.bucket];
        /* Saturation keeps admission arithmetic bounded even for many sources. */
        bucket->memory += cost.memory;
        if (bucket->memory > TA_SUMMARY_MEMORY) bucket->memory = TA_SUMMARY_MEMORY + 1;
        bucket->bytes += cost.bytes;
        if (bucket->bytes > TA_SUMMARY_BYTES) bucket->bytes = TA_SUMMARY_BYTES + 1;
        bucket->nodes += cost.nodes;
        if (bucket->nodes > TA_SUMMARY_NODES) bucket->nodes = TA_SUMMARY_NODES + 1;
    }
    /* The sources' records, and the links' marks: a source's reached, a function's open. */
    size_t overhead = (size_t)compilation->source_count * (sizeof(ta_summary_source) + 1) + count + 512;
    size_t available = ta_arena_room(arena);
    if (available <= overhead || overhead >= TA_SUMMARY_MEMORY) return true;
    ta_summary_budget room = {.memory = TA_SUMMARY_MEMORY - overhead, .bytes = TA_SUMMARY_BYTES, .nodes = TA_SUMMARY_NODES};
    if (room.memory > available - overhead) room.memory = available - overhead;
    uint32_t admitted = 0, selected = 0;
    for (uint32_t b = 0; b < TA_SUMMARY_BUCKETS; ++b) {
        const ta_summary_budget *bucket = &buckets[b];
        if (bucket->memory > room.memory || bucket->bytes > room.bytes || bucket->nodes > room.nodes) continue;
        admitted |= 1u << b;
        room.memory -= bucket->memory;
        room.bytes -= bucket->bytes;
        room.nodes -= bucket->nodes;
    }
    /* Count only admitted definitions: an oversized source must not consume summary
     * storage proportional to its functions. Excluded functions keep a NULL summary. */
    for (uint32_t f = 0; f < count; ++f) {
        ta_function *function = &program->functions[f];
        function->summary = NULL;
        if (function->source >= compilation->source_count || f + 1 == program->start_function ||
            f + 1 == program->module_body || function->evaluator || function->script || function->closure_entry ||
            function->text_end <= function->text_start) continue;
        ta_summary_budget cost = ta_summary_cost(unit, program, function->source);
        if (cost.memory && (admitted & (1u << cost.bucket)) && function->parameter_count <= TA_MAX_PARAMETERS) ++selected;
    }
    if (!selected) return true;
    ta_function_summary *summaries = ta_allocate(arena, (size_t)selected * sizeof *summaries, _Alignof(ta_function_summary));
    size_t temporary = arena->used;
    ta_summary_source *sources = ta_allocate(arena, (size_t)compilation->source_count * sizeof *sources, _Alignof(ta_summary_source));
    uint32_t *functions = ta_allocate(arena, (size_t)selected * sizeof *functions, _Alignof(uint32_t));
    if (!summaries || !sources || !functions) goto opt_out;
    ta_zero(summaries, (size_t)selected * sizeof *summaries);
    ta_zero(sources, (size_t)compilation->source_count * sizeof *sources);
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_summary_budget cost = ta_summary_cost(unit, program, s);
        if (!cost.memory || !(admitted & (1u << cost.bucket))) continue;
        ta_summary_source *source = &sources[s];
        const ta_resolved_source *resolved = &program->sources[s]->tree_facts->resolved;
        /* A source without its flow knows none of its functions' callers. */
        if (!resolved->flow.binding_function) continue;
        bool eval = false;
        for (uint32_t c = 0; c < resolved->call_count; ++c) eval = eval || resolved->calls[c].direct_eval;
        /* Eval invalidates only its own module's closed-world graph. */
        if (eval) continue;
        size_t mark = arena->used;
        source->definitions = ta_allocate(arena, ((size_t)resolved->function_count + 1) * sizeof(uint32_t), _Alignof(uint32_t));
        source->targets = ta_allocate(arena, ((size_t)resolved->binding_count + 1) * sizeof(uint32_t), _Alignof(uint32_t));
        source->bindings = ta_allocate(arena, (size_t)resolved->binding_count + 1, 1);
        source->called = ta_allocate(arena, (size_t)resolved->call_count + 1, 1);
        if (!source->definitions || !source->targets || !source->bindings || !source->called) {
            arena->used = mark;
            continue;
        }
        source->resolved = resolved;
        ta_zero(source->bindings, (size_t)resolved->binding_count + 1);
        ta_zero(source->called, (size_t)resolved->call_count + 1);
        for (uint32_t r = 0; r < resolved->function_count; ++r) source->definitions[r] = UINT32_MAX;
    }
    uint32_t next = 0;
    for (uint32_t f = 0; f < count; ++f) {
        ta_function *function = &program->functions[f];
        if (function->source >= compilation->source_count || !sources[function->source].resolved ||
            f + 1 == program->start_function || f + 1 == program->module_body || function->evaluator ||
            function->script || function->closure_entry || function->text_end <= function->text_start ||
            function->parameter_count > TA_MAX_PARAMETERS) continue;
        functions[next] = f;
        function->summary = &summaries[next++];
        /* What its own body does, which no caller changes: the scalar summaries' own reasons. */
        function->summary->escapes = function->rebound ||
            function->generator || function->async || function->names_arguments || !ta_plain_parameters(function);
    }
    for (uint32_t f = 0; f < count; ++f) {
        ta_function *function = &program->functions[f];
        if (!function->summary) continue;
        ta_summary_source *source = &sources[function->source];
        const ta_resolved_source *resolved = source->resolved;
        uint32_t own = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
            sizeof *resolved->functions}, function->text_start);
        if (own != TA_RESOLVE_NONE) source->definitions[own] = f;
        else function->summary->escapes = true;
    }
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        if (!sources[s].resolved) continue;
        ta_summary_walk walk = {.program = program, .source = &sources[s]};
        size_t mark = arena->used;
        if (!ta_summary_scan(unit, &walk, s)) {
            if (compilation->status != TA_TINYSCRIPT_OK) return false;
            /* No callers or returns from this source will be visited. Its functions
             * and the imports it can call must therefore become unknown boundaries. */
            sources[s].resolved = NULL;
            arena->used = mark;
        }
    }
    /* A binding's target: the definition of the function resolve's flow says it names for good. */
    for (uint32_t s = 0; s < compilation->source_count; ++s) {
        ta_summary_source *source = &sources[s];
        const ta_resolved_source *resolved = source->resolved;
        for (uint32_t b = 0; resolved && b < resolved->binding_count; ++b) {
            uint32_t function = resolved->flow.binding_function[b];
            source->targets[b] = function == TA_RESOLVE_NONE ? UINT32_MAX : source->definitions[function];
        }
    }
    /* The links between modules: each import of an exported function, by the binding it declares,
     * targets that function. An export stays open when a link reaches an importer that is not
     * summarized or that uses its binding other than by calling it (or exports it again). */
    bool *open = ta_allocate(arena, (size_t)count + 1, 1);
    bool *reached = ta_export_surfaces(compilation, program, true);
    if (!open || !reached) goto opt_out;
    ta_zero(open, (size_t)count + 1);
    for (const ta_export_entry *e = program->exports; e; e = e->next) {
        if (e->type || !e->name.length || !reached[e->source]) continue;
        ta_resolution resolved = ta_resolve_export(program, e->source, e->name);
        if (resolved.kind == TA_RESOLVED_LIMIT) goto opt_out;
        uint32_t function = ta_export_definition(program, resolved);
        if (function < count) open[function] = true;
    }
    for (uint32_t i = 0; i < program->import_count; ++i) {
        const ta_import *import = &program->imports[i];
        uint32_t function = ta_export_definition(program, import->resolved);
        if (function >= count || !program->functions[function].summary) continue;
        ta_summary_source *source = import->source < compilation->source_count ? &sources[import->source] : NULL;
        const ta_resolved_source *resolved = source ? source->resolved : NULL;
        uint32_t binding = resolved ? ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count,
            sizeof *resolved->bindings}, import->binding) : TA_RESOLVE_NONE;
        if (binding == TA_RESOLVE_NONE || resolved->flow.origin[binding] != TA_ORIGIN_IMPORT) {
            open[function] = true;
            continue;
        }
        source->targets[binding] = function;
        if (resolved->flow.binding_escape[binding] != 0) open[function] = true;
    }
    /* Every reason resolve's flow gives counts, but an export's when only links reach it: none
     * opens it, its module is neither the entry nor reached otherwise, and its binding is not
     * written (a live binding is no function for good, so the flow leaves it VALUE_USE). */
    for (uint32_t i = 0; i < next; ++i) {
        ta_function *function = &program->functions[functions[i]];
        const ta_resolved_source *resolved = sources[function->source].resolved;
        uint32_t own = resolved ? ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
            sizeof *resolved->functions}, function->text_start) : TA_RESOLVE_NONE;
        if (own == TA_RESOLVE_NONE) continue;
        uint32_t reasons = resolved->flow.escape[own];
        bool exported = function->exported || (reasons & TA_ESCAPE_EXPORTED);
        if (exported && !open[functions[i]] && !reached[function->source]) reasons &= ~(uint32_t)TA_ESCAPE_EXPORTED;
        else if (exported || open[functions[i]]) reasons |= TA_ESCAPE_EXPORTED;
        if (reasons) function->summary->escapes = true;
    }
    for (uint32_t i = 0; i < next; ++i) {
        ta_function *function = &program->functions[functions[i]];
        ta_function_summary *summary = function->summary;
        if (!sources[function->source].resolved) {
            summary->escapes = true;
            summary->result = TA_DYNAMIC;
        }
        summary->closed = !summary->escapes;
        if (!summary->closed)
            for (uint32_t p = 0; p < function->parameter_count; ++p) summary->parameters[p] = TA_DYNAMIC;
        if (!function->infer_result || function->generator || function->async)
            summary->result = TA_DYNAMIC;
    }
    bool changed, finalized = false;
    uint32_t rounds = 0;
    do {
        if (++rounds > TA_SUMMARY_ROUNDS) goto opt_out;
        changed = false;
        for (uint32_t s = 0; s < compilation->source_count; ++s) {
            if (!sources[s].resolved) continue;
            ta_summary_source *source = &sources[s];
            ta_summary_walk walk = {.program = program, .source = source, .nodes = source->nodes, .text = source->text};
            ta_summary_evaluate(&walk, source->count);
            const ta_resolved_source *resolved = source->resolved;
            for (uint32_t c = 0; c < resolved->call_count; ++c) {
                if (source->called[c]) continue;
                uint32_t binding = resolved->flow.call_target[c];
                uint32_t target = binding == TA_RESOLVE_NONE ? UINT32_MAX : source->targets[binding];
                if (target != UINT32_MAX)
                    for (uint32_t p = 0; p < program->functions[target].parameter_count; ++p)
                        ta_summary_add(&walk, &program->functions[target].summary->parameters[p], TA_DYNAMIC);
            }
            changed = changed || walk.changed;
        }
        /* A dependency cycle with no concrete seed is not a scalar proof. Promote
         * residual bottom to unknown and propagate that promotion before publishing. */
        if (!changed && !finalized) {
            finalized = true;
            for (uint32_t i = 0; i < next; ++i) {
                ta_function *function = &program->functions[functions[i]];
                ta_function_summary *summary = function->summary;
                if (summary->result == 0) { summary->result = TA_DYNAMIC; changed = true; }
                for (uint32_t p = 0; p < function->parameter_count; ++p)
                    if (summary->parameters[p] == 0) { summary->parameters[p] = TA_DYNAMIC; changed = true; }
            }
            for (uint32_t s = 0; s < compilation->source_count; ++s)
                if (sources[s].resolved)
                    for (uint32_t b = 0; b < sources[s].resolved->binding_count; ++b)
                        if (sources[s].bindings[b] == 0) { sources[s].bindings[b] = TA_DYNAMIC; changed = true; }
        }
    } while (changed);
    for (uint32_t i = 0; i < next; ++i) {
        ta_function *function = &program->functions[functions[i]];
        ta_function_summary *summary = function->summary;
        for (uint32_t p = 0; p < function->parameter_count; ++p) {
            if (summary->parameters[p] == 0) summary->parameters[p] = TA_DYNAMIC;
            /* An unknown or mixed input from known callers also overrides the numeric
             * default. Otherwise passing a record through a callback forces dispatch. */
            if (summary->closed && (function->inferred_parameters & (1u << p)))
                function->parameter_types[p] = summary->parameters[p];
        }
        if (summary->result == 0) summary->result = TA_DYNAMIC;
        summary->result_proven = ta_summary_scalar(summary->result);
        if (function->infer_result && summary->result_proven) {
            function->result_type = summary->result;
            function->infer_result = false;
        }
    }
    arena->used = temporary;
    return true;
opt_out:
    for (uint32_t f = 0; f < count; ++f) program->functions[f].summary = NULL;
    arena->used = original;
    return true;
}

typedef struct { uint32_t index; uint32_t position, call_position; } ta_pending_body;

/* The resolve pass's tables of a definition's source, and its function's index there (TA_RESOLVE_NONE
 * for a script's entry or a function no tree holds). */
static uint32_t ta_definition_function(const ta_program *program, const ta_function *function, const ta_resolved_source **resolved)
{
    const ta_source_facts *facts = program->sources[function->source];
    *resolved = NULL;
    if (function->script || facts->tree_facts == NULL) return TA_RESOLVE_NONE;
    *resolved = &facts->tree_facts->resolved;
    return ta_resolve_find((ta_resolve_table){(*resolved)->functions, (*resolved)->function_count, sizeof *(*resolved)->functions},
        function->text_start);
}

bool ta_call_receiver_independent(const ta_program *program, uint32_t definition)
{
    if (definition >= program->definitions) return false;
    const ta_resolved_source *resolved;
    uint32_t own = ta_definition_function(program, &program->functions[definition], &resolved);
    return own != TA_RESOLVE_NONE && !resolved->functions[own].reads_receiver && !resolved->functions[own].sees_eval;
}

/* An inferred number is no proof about a receiver, a callable, or a value an
 * export forwards unchanged. Keep contracts and closed scalar proofs intact. */
static void ta_widen_parameters(const ta_program *program, ta_function *function)
{
    if (function->specialization != NULL) return;
    const ta_resolved_source *resolved;
    uint32_t own = ta_definition_function(program, function, &resolved);
    if (own == TA_RESOLVE_NONE || !function->inferred_parameters) return;
    uint32_t candidates = function->inferred_parameters;
    for (uint32_t j = 0; j < function->parameter_count; ++j) {
        if (!(candidates & (1u << j))) continue;
        if (function->parameters[j].length == 0 ||
            (function->summary && function->summary->closed && ta_summary_scalar(function->summary->parameters[j])))
            candidates &= ~(1u << j);
    }
    if (!candidates) return;
    bool exported = function->exported ||
        (resolved->flow.escape && own < resolved->function_count && (resolved->flow.escape[own] & TA_ESCAPE_EXPORTED));
    uint32_t scope = resolved->functions[own].scope;
    for (uint32_t i = resolved->scopes[scope].first_binding; i != TA_RESOLVE_NONE && candidates; i = resolved->bindings[i].next) {
        const ta_resolved_binding *binding = &resolved->bindings[i];
        if (binding->kind != TA_BIND_PARAMETER && binding->kind != TA_BIND_VAR && binding->kind != TA_BIND_FUNCTION) continue;
        if (!binding->called && !binding->receiver && !(exported && binding->forwarded)) continue;
        for (uint32_t j = 0; j < function->parameter_count; ++j) {
            if (!(candidates & (1u << j)) || !ta_resolve_same_name(binding->name, function->parameters[j])) continue;
            function->parameter_types[j] = TA_DYNAMIC;
            candidates &= ~(1u << j);
        }
    }
}

/* Schedule referenced functions too: passing a function as an argument or storing it in a
 * private record can expose a direct call after inlining. This is a dependency, not proof
 * that the reference calls the function or that the function does not escape. */
typedef struct { const bool *active; uint32_t *position, *call_position; } ta_callee_search;

/* A callee whose representation must settle before its caller is lowered: an inferred result or
 * parameter, or any typed result. Written bodies and the active stack stop cycles. */
static bool ta_callee_dependency(const ta_function *callee, uint32_t index, ta_callee_search search)
{
    return callee != NULL && !ta_function_written(callee) && !search.active[index] &&
        (callee->infer_result || callee->inferred_parameters ||
         (callee->result_type != TA_DYNAMIC && callee->result_type != TA_VOID));
}

static uint32_t ta_next_callee(const ta_program *program, const ta_function *function, ta_callee_search search)
{
    const ta_resolved_source *resolved;
    uint32_t own = ta_definition_function(program, function, &resolved);
    if (own == TA_RESOLVE_NONE) return UINT32_MAX;
    const ta_callable_source at = {program, function->source, resolved};
    if (!*search.position) {
        *search.position = ta_tree_first_reference(resolved, function->body);
        *search.call_position = 0;
    }
    while (*search.position < resolved->reference_count) {
        const ta_resolved_reference *reference = &resolved->references[*search.position];
        if (reference->start >= resolved->functions[own].end) break;
        while (*search.call_position < resolved->call_count &&
               resolved->calls[*search.call_position].reference < *search.position)
            ++*search.call_position;
        uint32_t call = *search.call_position < resolved->call_count &&
            resolved->calls[*search.call_position].reference == *search.position ? *search.call_position : TA_RESOLVE_NONE;
        const ta_resolved_call *edge = call == TA_RESOLVE_NONE ? NULL : &resolved->calls[call];
        if (reference->function != own || reference->binding == TA_RESOLVE_NONE) {
            ++*search.position;
            continue;
        }
        uint32_t target = edge != NULL ? edge->definition : TA_RESOLVE_NONE;
        if (target == TA_RESOLVE_NONE)
            target = ta_callable_definition(at, reference->binding);
        if (call != TA_RESOLVE_NONE && target != UINT32_MAX) {
            if (function->specialization != NULL) {
                const ta_specialization_variant *forwarded = ta_specialization_forwarded(
                    &(ta_specialization_forward_request){program, function, call, target});
                if (forwarded != NULL && forwarded->definition < program->function_count) {
                    if (ta_callee_dependency(&program->functions[forwarded->definition], forwarded->definition, search))
                        return forwarded->definition;
                    bool joint = false;
                    for (uint32_t p = 0; p < TA_MAX_PARAMETERS && !joint; ++p)
                        joint = forwarded->record_shapes[p] != NULL;
                    if (joint && forwarded->callback_count != 0) {
                        const ta_specialization_variant *callback_only = ta_specialization_callback_only(
                            &(ta_specialization_callback_request){program, target, forwarded->callbacks,
                                forwarded->callback_count});
                        if (callback_only != NULL && callback_only->definition < program->function_count &&
                            ta_callee_dependency(&program->functions[callback_only->definition],
                                callback_only->definition, search))
                            return callback_only->definition;
                    }
                }
            }
            const ta_call_specialization *plan = ta_call_specialization_for(&(ta_call_specialization_request){
                program, function->source, call, target});
            if (plan != NULL && plan->variant < program->function_count) {
                if (ta_callee_dependency(&program->functions[plan->variant], plan->variant, search))
                    return plan->variant;
                if ((plan->flags & (TA_SPECIALIZATION_CALLBACK | TA_SPECIALIZATION_RECORD)) ==
                        (TA_SPECIALIZATION_CALLBACK | TA_SPECIALIZATION_RECORD) && plan->callbacks != NULL) {
                    const ta_specialization_variant *callback_only = ta_specialization_callback_only(
                        &(ta_specialization_callback_request){program, target, plan->callbacks, plan->callback_count});
                    if (callback_only != NULL && callback_only->definition < program->function_count &&
                        ta_callee_dependency(&program->functions[callback_only->definition],
                            callback_only->definition, search))
                        return callback_only->definition;
                }
            }
        }
        const ta_function *callee = target == UINT32_MAX ? NULL : &program->functions[target];
        if (target != UINT32_MAX && ta_callee_dependency(callee, target, search)) return target;
        ++*search.position;
    }
    return UINT32_MAX;
}

/* Infer unannotated results before compiling callers. The work list keeps
 * module traversal off the C stack. A call back into an active body retains
 * its assumed representation and is checked when that body finishes. */
static bool ta_compile_functions(ta_compilation *compilation, ta_program *program, const ta_tree_unit *unit)
{
    uint32_t count = program->function_count;
    ta_pending_body *pending = ta_allocate(&compilation->arena, (size_t)count * sizeof *pending + 1, _Alignof(ta_pending_body));
    bool *active = ta_allocate(&compilation->arena, (size_t)count + 1, _Alignof(bool));
    if (!pending || !active) return false;
    ta_zero(active, count);
    for (uint32_t root = 0; root < program->function_count; ++root) {
        if (ta_function_written(&program->functions[root]) || root + 1 == program->start_function ||
            root + 1 == program->module_body) continue;
        pending[0] = (ta_pending_body){root, 0, 0};
        active[root] = true;
        uint32_t depth = 1;
        while (depth != 0) {
            ta_pending_body *entry = &pending[depth - 1];
            ta_function *function = &program->functions[entry->index];
            uint32_t dependency = ta_next_callee(program, function, (ta_callee_search){active, &entry->position,
                &entry->call_position});
            if (dependency != UINT32_MAX) {
                active[dependency] = true;
                pending[depth++] = (ta_pending_body){dependency, 0, 0};
                continue;
            }
            ta_widen_parameters(program, function);
            ta_place reader = {compilation, program->sources[function->source], function->source, function->body};
            /* A private variant shares its source definition's nested closures. */
            uint32_t owner = function->specialization != NULL ? function->specialization->source : entry->index;
            ta_body body = {.function = function, .owner = owner, .program = program, .library = program->builtins, .writer = {&program->code, false}};
            if (function->generator && function->result_type == TA_VOID) {
                /* A host generator's return at a yield completes with the value a RETURN resume sends, of any type. */
                function->result_type = TA_DYNAMIC;
                function->infer_result = false;
            }
            /* Every function lowers from its tree; one it cannot lower fails the compilation. */
            if (!ta_tree_function(unit, &reader, &body)) return false;
            active[entry->index] = false;
            --depth;
        }
    }
    return true;
}


/* promise_operation's codes the start uses (promise.c): the body's settlement, the driver's run mode. */
enum { TA_PROMISE_SETTLED = 10, TA_PROMISE_RUN_JOBS = 16 };

ta_ir *ta_start_begin(ta_start_tree *tree, ta_body *body, uint8_t result)
{
    tree->body = body;
    ta_ir_begin(&tree->ir, body->program->scratch);
    tree->ir.result = result;
    tree->ir.program = body->program;
    return &tree->ir;
}

bool ta_start_write(ta_start_tree *tree, uint32_t root)
{
    ta_ir *ir = &tree->ir;
    bool written = ta_ir_prepare(ir, &root, true) && ta_ir_emit_code(ir, tree->body, root);
    ta_ir_end(ir);
    return ta_body_written(tree->body) && written;
}

static uint32_t ta_start_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

static uint32_t ta_start_word(ta_ir *ir, int32_t value)
{
    return ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = value, .type = TA_BOOLEAN});
}

/* promise_operation(code, the two values), as the start calls it. */
static uint32_t ta_start_promise(ta_ir *ir, unsigned operation, const uint32_t values[2])
{
    uint32_t code = ta_ir_box(ir, ta_ir_f64_const(ir, (ta_ir_f64_const_fields){.f64 = operation}), 0);
    uint32_t arguments[3] = {code, values[0], values[1]};
    return ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_PROMISE_OPERATION,
        .type = TA_DYNAMIC, .arguments = {arguments, 3}});
}

/* The rebound module functions' bindings, set before any module runs, as InitializeEnvironment
 * makes function declarations (16.2.1.6.4): an importer in a cycle may call one early. */
static bool ta_start_bindings(ta_body *body)
{
    ta_program *p = body->program;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID});
    bool any = false;
    for (const ta_module_binding *b = p->bindings; b; b = b->next) {
        if (!b->function || !ta_address_definition(body, b->function - 1)) {
            if (b->function) {
                ta_ir_end(ir);
                return false;
            }
            continue;
        }
        int32_t slot = (int32_t)(TA_FIRST_GUEST_SLOT + b->function - 1);
        uint32_t value = !p->linked ? ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = slot, .type = TA_FUNCTION}) :
            ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW, .type = TA_FUNCTION,
                .arguments = {(uint32_t[]){ta_start_word(ir, slot), ta_start_word(ir, 0)}, 2}});
        ta_ir_attach(ir, root, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = b->index, .variable = TA_DYNAMIC,
            .value = ta_ir_box(ir, value, 0)}));
        any = true;
    }
    if (!any) {
        ta_ir_end(ir);
        return true;
    }
    return ta_start_write(&tree, root);
}

/* One await of undefined, its value dropped: what a module's importers wait for after a module
 * with a top-level await (ta_tree_await's tree). */
uint32_t ta_start_awaited(ta_ir *ir, const ta_body *body, uint32_t awaited)
{
    uint32_t self = body->generator - 1, value = self + 1;
    uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = self, .type = TA_BOOLEAN}), awaited};
    uint32_t yielded = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_YIELD,
        .type = TA_DYNAMIC, .arguments = {arguments, 2}});
    body->program->exception_tag = true;
    uint32_t thrown = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC});
    uint32_t throw = ta_ir_throw(ir, (ta_ir_throw_fields){.tag = 0, .values = {&thrown, 1}});
    uint32_t resume = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_RESUME_KIND, .type = TA_BOOLEAN});
    uint32_t is_throw = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_EQ, .type = TA_BOOLEAN,
        .left = resume, .right = ta_start_word(ir, TA_TINYSCRIPT_THROW)});
    uint32_t steps[3] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = value, .variable = TA_DYNAMIC, .value = yielded}),
                         ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = is_throw,
                             .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&throw, 1}})}),
                         ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = value, .type = TA_DYNAMIC})};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 3}});
}

static bool ta_start_await(ta_body *body)
{
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    return ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_awaited(ir, body, ta_start_undefined(ir))}));
}

/* The module's evaluation ends with the jobs it queued run (9.5, HostEnqueuePromiseJob: the
 * queue empties once no code runs), before the export the host called: the driver's run mode. */
static uint32_t ta_start_run_jobs(ta_ir *ir)
{
    return ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_promise(ir, TA_PROMISE_RUN_JOBS, (uint32_t[]){ta_start_undefined(ir), ta_start_undefined(ir)})});
}

/* A module's flag set to true, when it has the flag (ta_module_plan's entered and finished). */
static bool ta_start_flag(ta_body *body, uint32_t global)
{
    if (!global) return true;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    return ta_start_write(&tree, ta_ir_global_set(ir, (ta_ir_global_set_fields){.global = global - 1, .variable = TA_BOOLEAN,
        .value = ta_start_word(ir, 1)}));
}

/* asyncEvaluate(the evaluator), its promise dropped, or awaited (the root's, which the start's body
 * settles on). */
static bool ta_start_evaluate(ta_body *body, uint32_t evaluator, bool awaited)
{
    ta_program *p = body->program;
    uint32_t helper = p->evaluate_helper ? ta_find_function(p, p->evaluate_helper - 1, ta_text("asyncEvaluate")) : UINT32_MAX;
    ta_start_tree tree;
    ta_ir *ir = ta_start_begin(&tree, body, TA_VOID);
    uint32_t argument = ta_tree_evaluator_value(ir, body, evaluator - 1);
    if (helper == UINT32_MAX || argument == 0) return false;
    uint32_t promise = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = helper, .type = TA_DYNAMIC,
        .arguments = {&argument, 1}});
    if (awaited) promise = ta_start_awaited(ir, body, promise);
    return ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = promise}));
}

/* Evaluate dependencies in source import order. Visiting an active module
 * closes a cycle without executing its declarations twice. All expressions
 * share a single start frame, irrespective of how many modules are linked.
 * Each piece passes through the common machine pipeline into the selected backend. */
static bool ta_compile_initializers(ta_compilation *compilation, ta_program *p, const ta_tree_unit *unit)
{
    if (!p->start_function) return true;
    ta_function *fn = &p->functions[ta_module_steps(p) - 1];
    ta_body body = {.function = fn, .owner = ta_module_steps(p) - 1, .program = p, .library = p->builtins, .writer = {&p->code, false}};
    if (!ta_body_series_begin(&body, &compilation->arena)) return false;
    if (p->module_body) {
        /* An async function's start (27.7.5.1), whose callee operand async_start drops. */
        uint32_t self = ta_frame_local(p->scratch, fn, TA_BOOLEAN);
        if (ta_frame_local(p->scratch, fn, TA_DYNAMIC) != self + 1 || ta_frame_local(p->scratch, fn, TA_BOOLEAN) != self + 2) return false;
        body.generator = self + 1;
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
        uint32_t argument = ta_start_undefined(ir);
        uint32_t started = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_ASYNC_START,
            .type = TA_BOOLEAN, .arguments = {&argument, 1}});
        if (!ta_start_write(&tree, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = self, .variable = TA_BOOLEAN, .value = started})))
            return false;
    }
    if (!ta_start_bindings(&body)) return false;
    uint32_t root = compilation->request->entry_source, sources = compilation->source_count;
    struct ta_visit { uint32_t source; const ta_dependency *next; };
    bool *visited = ta_allocate(&compilation->arena, sources, _Alignof(bool));
    struct ta_visit *stack = ta_allocate(&compilation->arena, (size_t)sources * sizeof *stack, _Alignof(struct ta_visit));
    if (!visited || !stack) return false;
    ta_zero(visited, sources);
    stack[0] = (struct ta_visit){root, p->plans[root].dependency};
    visited[root] = true;
    /* A module in an import defer's graph is evaluating from here until its steps end. */
    if (!ta_start_flag(&body, p->plans[root].entered)) return false;
    uint32_t depth = 1;
    while (depth) {
        struct ta_visit *top = &stack[depth - 1];
        if (top->next) {
            uint32_t target = top->next->source;
            top->next = top->next->next;
            if (!visited[target]) {
                visited[target] = true;
                stack[depth++] = (struct ta_visit){target, p->plans[target].dependency};
                if (!ta_start_flag(&body, p->plans[target].entered)) return false;
            }
            continue;
        }
        /* The module's statements and its bindings' initializers, lowered from its tree. */
        ta_place r = {compilation, p->sources[top->source], top->source, 0};
        const ta_module_plan *plan = &p->plans[top->source];
        if (plan->eager) {
            /* A module with a top-level await, or one waiting for such a module (ta_plan_async_start):
             * its evaluation is started, and runs on while the start goes on to its siblings; what
             * imports it awaits it in its own evaluator. */
            if (!ta_start_evaluate(&body, plan->evaluator, false)) return false;
        } else if (plan->evaluated && plan->evaluator) {
            /* One an import defer may evaluate first (ta_plan_dynamic_imports): its evaluator, once. */
            ta_start_tree tree;
            ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
            uint32_t call = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = plan->evaluator - 1, .type = TA_DYNAMIC});
            if (!ta_start_write(&tree, ta_ir_drop(ir, (ta_ir_drop_fields){.value = call}))) return false;
        } else if ((plan->first && !ta_tree_module(unit, &r, &body)) || !ta_start_flag(&body, plan->finished)) return false;
        /* Its importers run from the reaction job its fulfilled evaluation queues
         * (AsyncModuleExecutionFulfilled, 16.2.1.5.3.4), after the jobs it queued: one await. */
        if (p->plans[top->source].awaits && !plan->eager && depth > 1 && !ta_start_await(&body)) return false;
        --depth;
    }
    if (p->plans[root].eager && !ta_start_evaluate(&body, p->plans[root].evaluator, true)) return false;
    if (p->module_body) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_DYNAMIC);
        uint32_t generator = body.generator;
        uint32_t arguments[2] = {ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = generator - 1, .type = TA_BOOLEAN}),
                                 ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = generator, .type = TA_DYNAMIC})};
        uint32_t steps[2] = {ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = generator, .variable = TA_DYNAMIC, .value = ta_start_undefined(ir)}),
                             ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_GENERATOR_RETURN,
                                 .type = TA_DYNAMIC, .arguments = {arguments, 2}})};
        if (!ta_start_write(&tree, ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, 2}}))) return false;
        if (!ta_body_finish(&body)) return false;
        fn = &p->functions[p->start_function - 1];
        body = (ta_body){.function = fn, .owner = p->start_function - 1, .program = p, .library = p->builtins, .writer = {&p->code, body.writer.failed}};
        /* The start calls the body, runs the jobs, then settles on the body's promise (d-tla-settle). */
        p->exception_tag = true;
        ir = ta_start_begin(&tree, &body, TA_VOID);
        uint32_t settled = ta_start_undefined(ir);
        if (p->uses_promise) {
            uint32_t then[2] = {ta_start_run_jobs(ir), settled};
            settled = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {then, 2}});
        }
        uint32_t evaluated = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){.definition = p->module_body - 1, .type = TA_DYNAMIC});
        uint32_t settle = ta_ir_drop(ir, (ta_ir_drop_fields){.value = ta_start_promise(ir, TA_PROMISE_SETTLED, (uint32_t[]){evaluated, settled})});
        if (!ta_body_series_begin(&body, &compilation->arena) || !ta_start_write(&tree, settle)) return false;
    } else if (p->uses_promise) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, &body, TA_VOID);
        if (!ta_start_write(&tree, ta_start_run_jobs(ir))) return false;
    }
    if (!ta_body_finish(&body)) return false;
    return ta_body_written(&body);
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

/* Session variables are identifier names, distinct; the realm checks slots against its count. */
static bool ta_valid_session_variables(const ta_tinyscript_compile_request *request)
{
    if (request->session_variable_count && !request->session_variables) return false;
    for (uint32_t i = 0; i < request->session_variable_count; ++i) {
        ta_bytes name = request->session_variables[i].name;
        if (!ta_valid_layout_name(name)) return false;
        for (size_t k = 0; k < name.length; ++k) {
            uint8_t unit = name.data[k];
            bool letter = (unit >= 'a' && unit <= 'z') || (unit >= 'A' && unit <= 'Z') || unit == '_' || unit == '$';
            if (!letter && !(k && unit >= '0' && unit <= '9') && unit < 0x80) return false;
        }
        for (uint32_t j = 0; j < i; ++j)
            if (ta_equal(name, request->session_variables[j].name)) return false;
    }
    return true;
}

/* Lines and byte columns in the sources: each source's line starts, found once when a site first
 * names it, then searched. Functions are not in source order, so reading forward from the last site
 * would read a source again for each function that goes back in it. */
typedef struct { const uint32_t *starts; size_t count; } ta_line_starts;

typedef struct {
    const ta_tinyscript_source *sources;
    ta_arena *scratch;
    ta_line_starts *lines; /* per source; starts is NULL until a site names it */
    uint32_t line, column;
} ta_source_cursor;

static bool ta_locate(ta_source_cursor *cursor, uint32_t source, uint32_t offset)
{
    ta_bytes text = cursor->sources[source].text;
    ta_line_starts *lines = &cursor->lines[source];
    if (lines->starts == NULL) {
        size_t count = 1;
        for (size_t at = 0; at < text.length; ++at) count += text.data[at] == '\n';
        uint32_t *line_starts = ta_allocate(cursor->scratch, count * sizeof *line_starts, _Alignof(uint32_t));
        if (line_starts == NULL) return false;
        size_t line = 0;
        line_starts[line++] = 0;
        for (size_t at = 0; at < text.length; ++at)
            if (text.data[at] == '\n') line_starts[line++] = (uint32_t)at + 1;
        *lines = (ta_line_starts){line_starts, count};
    }
    const uint32_t *line_starts = lines->starts;
    if (offset > text.length) offset = (uint32_t)text.length;
    size_t low = 0, high = lines->count; /* the last line start at or before offset */
    while (high - low > 1) {
        size_t middle = low + (high - low) / 2;
        if (line_starts[middle] <= offset) low = middle;
        else high = middle;
    }
    cursor->line = (uint32_t)low + 1;
    cursor->column = offset - line_starts[low] + 1;
    return true;
}

/* tinyscript.positions: each function's position sites, by instruction ordinal, with their line and
 * column. Selection keeps the ordinals; source lookup and serialization stay here. */
static bool ta_collect_positions(const ta_compilation *compilation, ta_program *program)
{
    uint32_t count = 0;
    for (const ta_position_site *site = program->positions; site != NULL; site = site->previous) ++count;
    if (count == 0) return true;
    size_t names = 5;
    for (uint32_t source = 0; source < compilation->source_count; ++source)
        names += 5 + compilation->sources[source].name.length;
    const ta_position_site **sites = ta_allocate(program->scratch, count * sizeof *sites, _Alignof(ta_position_site *));
    uint8_t *entry_bytes = ta_allocate(program->scratch, (size_t)count * 25, 1);
    uint8_t *section_bytes = ta_allocate(program->scratch, names + 5 + (size_t)count * 25, 1);
    if (sites == NULL || entry_bytes == NULL || section_bytes == NULL) return false;
    uint32_t index = count;
    for (const ta_position_site *site = program->positions; site != NULL; site = site->previous) sites[--index] = site;
    ta_buffer entry_buffer = {entry_bytes, (size_t)count * 25, 0};
    ta_writer entries = {&entry_buffer, false};
    ta_line_starts *lines = ta_allocate(program->scratch, compilation->source_count * sizeof *lines, _Alignof(ta_line_starts));
    if (lines == NULL) return false;
    for (uint32_t source = 0; source < compilation->source_count; ++source) lines[source] = (ta_line_starts){0};
    ta_source_cursor cursor = {compilation->sources, program->scratch, lines, 0, 0};
    uint32_t entry_count = 0, written_function = 0;
    for (uint32_t function = 0; function < program->function_count; ++function) {
        ta_bytes code = program->functions[function].code;
        if (code.data == NULL || code.length == 0) continue;
        uint32_t next = 0, end = count;
        while (next < end) {
            uint32_t middle = next + (end - next) / 2;
            if (sites[middle]->at < code.data) next = middle + 1;
            else end = middle;
        }
        bool first = true;
        uint32_t written_ordinal = 0, line = 0, column = 0, source = 0;
        while (next < count && sites[next]->at < code.data + code.length) {
            while (next + 1 < count && sites[next + 1]->at == sites[next]->at) ++next;
            const ta_position_site *site = sites[next++];
            if (!ta_locate(&cursor, site->source, site->offset)) return false;
            /* A wrapped source's first line starts after its wrapper's prefix. */
            uint32_t at_column = cursor.column;
            if (cursor.line == 1) {
                uint32_t shift = ta_source_shift_of(compilation, site->source);
                at_column = at_column > shift ? at_column - shift : 1;
            }
            if (first || site->source != source || cursor.line != line || at_column != column) {
                uint32_t wasm = program->intrinsic_count + function;
                ta_write_unsigned(&entries, wasm - written_function);
                ta_write_unsigned(&entries, first ? site->ordinal : site->ordinal - written_ordinal);
                ta_write_unsigned(&entries, site->source);
                ta_write_unsigned(&entries, cursor.line);
                ta_write_unsigned(&entries, at_column);
                written_function = wasm;
                written_ordinal = site->ordinal;
                source = site->source;
                line = cursor.line;
                column = at_column;
                first = false;
                ++entry_count;
            }
        }
    }
    ta_buffer section_buffer = {section_bytes, names + 5 + (size_t)count * 25, 0};
    ta_writer section = {&section_buffer, false};
    ta_write_unsigned(&section, compilation->source_count);
    for (uint32_t source = 0; source < compilation->source_count; ++source) {
        ta_write_unsigned(&section, (uint32_t)compilation->sources[source].name.length);
        ta_write(&section, compilation->sources[source].name);
    }
    ta_write_unsigned(&section, entry_count);
    ta_write(&section, (ta_bytes){entry_buffer.data, entry_buffer.length});
    if (entries.failed || section.failed) return false;
    program->position_section = (ta_bytes){section_buffer.data, section_buffer.length};
    return true;
}

/* tinyscript.bc-positions: same delta format as tinyscript.positions, keyed by register PC. */
static bool ta_collect_bc_positions(const ta_compilation *compilation, ta_program *program)
{
    uint32_t count = 0;
    for (const ta_bc_position_site *site = program->bc_positions; site != NULL; site = site->previous)
        if (site->owner < program->function_count && program->functions[site->owner].bc_code.length != 0)
            ++count;
    if (count == 0) return true;
    size_t names = 5;
    for (uint32_t source = 0; source < compilation->source_count; ++source)
        names += 5 + compilation->sources[source].name.length;
    const ta_bc_position_site **sites = ta_allocate(program->scratch, count * sizeof *sites, _Alignof(ta_bc_position_site *));
    uint8_t *entry_bytes = ta_allocate(program->scratch, (size_t)count * 25, 1);
    uint8_t *section_bytes = ta_allocate(program->scratch, names + 5 + (size_t)count * 25, 1);
    if (sites == NULL || entry_bytes == NULL || section_bytes == NULL) return false;
    uint32_t index = count;
    for (const ta_bc_position_site *site = program->bc_positions; site != NULL; site = site->previous)
        if (site->owner < program->function_count && program->functions[site->owner].bc_code.length != 0)
            sites[--index] = site;
    ta_buffer entry_buffer = {entry_bytes, (size_t)count * 25, 0};
    ta_writer entries = {&entry_buffer, false};
    ta_line_starts *lines = ta_allocate(program->scratch, compilation->source_count * sizeof *lines, _Alignof(ta_line_starts));
    if (lines == NULL) return false;
    for (uint32_t source = 0; source < compilation->source_count; ++source) lines[source] = (ta_line_starts){0};
    ta_source_cursor cursor = {compilation->sources, program->scratch, lines, 0, 0};
    uint32_t entry_count = 0, written_function = 0;
    for (uint32_t function = 0; function < program->function_count; ++function) {
        if (program->functions[function].bc_code.length == 0) continue;
        bool first = true;
        uint32_t written_ordinal = 0, line = 0, column = 0, source = 0;
        for (uint32_t i = 0; i < count; ++i) {
            const ta_bc_position_site *site = sites[i];
            if (site->owner != function) continue;
            if (!ta_locate(&cursor, site->source, site->offset)) return false;
            uint32_t at_column = cursor.column;
            if (cursor.line == 1) {
                uint32_t shift = ta_source_shift_of(compilation, site->source);
                at_column = at_column > shift ? at_column - shift : 1;
            }
            if (first || site->source != source || cursor.line != line || at_column != column) {
                uint32_t wasm = program->intrinsic_count + function;
                ta_write_unsigned(&entries, wasm - written_function);
                ta_write_unsigned(&entries, first ? site->rpc : site->rpc - written_ordinal);
                ta_write_unsigned(&entries, site->source);
                ta_write_unsigned(&entries, cursor.line);
                ta_write_unsigned(&entries, at_column);
                written_function = wasm;
                written_ordinal = site->rpc;
                source = site->source;
                line = cursor.line;
                column = at_column;
                first = false;
                ++entry_count;
            }
        }
    }
    if (entries.failed || entry_count == 0) return !entries.failed;
    ta_buffer section_buffer = {section_bytes, names + 5 + entry_buffer.length, 0};
    ta_writer section = {&section_buffer, false};
    ta_write_unsigned(&section, compilation->source_count);
    for (uint32_t source = 0; source < compilation->source_count; ++source) {
        ta_write_unsigned(&section, (uint32_t)compilation->sources[source].name.length);
        ta_write(&section, compilation->sources[source].name);
    }
    ta_write_unsigned(&section, entry_count);
    ta_write(&section, (ta_bytes){entry_buffer.data, entry_buffer.length});
    if (section.failed) return false;
    program->bc_position_section = (ta_bytes){section_buffer.data, section_buffer.length};
    return true;
}

/* A request the API refuses before compiling anything: INVALID, with what is wrong with it. */
static ta_tinyscript_status ta_invalid_request(ta_tinyscript_compile_result *result, const char *message)
{
    if (result != NULL) result->diagnostic = (ta_tinyscript_diagnostic){message, 0, 0, {0}};
    return TA_TINYSCRIPT_INVALID;
}

/* The LIMIT a host meets with a larger image buffer, not a larger workspace. */
static const char ta_image_full[] = "the image exceeds its output buffer";

static ta_tinyscript_status ta_compile_lowered(const ta_compile_call *compile, ta_program **made, ta_compilation *compilation);

static ta_tinyscript_status ta_compile_parsed(const ta_compile_call *compile, ta_program **made, ta_tree_trees *trees)
{
    const ta_tinyscript_compile_request *request = compile->request;
    ta_tinyscript_compile_result *result = compile->result;
    if (request == NULL || result == NULL || request->source_count == 0 ||
        request->entry_source >= request->source_count ||
        request->sources == NULL || request->workspace.data == NULL || result->image.data == NULL)
        return ta_invalid_request(result, "a compile request without sources, an entry among them, a workspace or an image buffer");
    if (request->script_count > request->source_count || (request->script_count && !request->scripts) || !ta_valid_layouts(request) ||
        !ta_valid_session_variables(request) || request->target > TA_TINYSCRIPT_TARGET_WASM)
        return ta_invalid_request(result, "a compile request whose scripts, layouts, target or session variables are not valid");
    for (uint32_t i = 0; i < request->script_count; ++i) {
        ta_tinyscript_script unit = request->scripts[i];
        if (unit.source >= request->source_count || !unit.export_name.data || !unit.export_name.length ||
            unit.export_name.length > UINT32_MAX || !ta_valid_utf8(unit.export_name) ||
            ta_equal(unit.export_name, ta_text("tinyscript.exception")) ||
            ta_equal(unit.export_name, ta_text("memory")))
            return ta_invalid_request(result, "a script whose source or export name is not valid");
        if (unit.declare_name.length &&
            (!unit.declare_name.data || unit.declare_name.length > UINT32_MAX || !ta_valid_utf8(unit.declare_name) ||
             ta_equal(unit.declare_name, ta_text("tinyscript.exception")) ||
             ta_equal(unit.declare_name, ta_text("memory")) || ta_equal(unit.declare_name, unit.export_name)))
            return ta_invalid_request(result, "a script whose declaration entry's name is not valid");
    }
    result->image.length = 0;
    result->diagnostic = (ta_tinyscript_diagnostic){0};
    ta_compilation compilation = {
        .request = request, .trees = trees, .source_count = request->source_count, .diagnostic = &result->diagnostic,
        .arena = {.data = request->workspace.data, .capacity = request->workspace.capacity},
        .wrapped = compile->wrapped, .lookup = compile->lookup,
    };
    ta_tinyscript_status status = ta_compile_lowered(compile, made, &compilation);
    ta_program *program = *made;
    /* An early error in a module only an import() reaches rejects that import() when it runs, which is
     * not built: the program is refused, not reported invalid. Asked here, while the arena the
     * program's scratch names, a local of this call, is alive. */
    ta_tinyscript_diagnostic *diagnostic = &result->diagnostic;
    if (status == TA_TINYSCRIPT_INVALID && program && program->dynamic_imports && diagnostic->source < program->source_capacity &&
        !ta_statically_reached(program, request, diagnostic->source)) {
        diagnostic->message = "an import()ed module with an early error rejects its import(), which is not supported";
        status = TA_TINYSCRIPT_UNSUPPORTED;
    }
    if (program) program->scratch = NULL;
    return status;
}

/* The compile of a valid request into `compilation`, whose arena the program takes its scratch
 * from: the program is the caller's in *made even when the compile fails. */
static ta_tinyscript_status ta_compile_lowered(const ta_compile_call *compile, ta_program **made, ta_compilation *compilation)
{
    ta_tinyscript_compiler *compiler = compile->compiler;
    const ta_tinyscript_compile_request *request = compile->request;
    ta_tinyscript_compile_result *result = compile->result;
    ta_program *program = ta_allocate(&compilation->arena, sizeof *program, _Alignof(ta_program));
    if (program == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(program, sizeof *program);
    *made = program;
    program->scratch = &compilation->arena;
    program->literal_base = compile->literal_base;
    program->linked = compile->linked;
    program->builtins = compile->builtins;
    program->exception_tag = compile->linked;
    program->target = request->target;
    /* The host module, namespace modules and resolved imports join the
     * request's sources as the table grows. */
    if (!ta_reserve_sources(compilation, program, request->source_count + 1)) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t index = 0; index < request->source_count; ++index) {
        ta_tinyscript_source source = request->sources[index];
        if (source.name.length == 0 || source.name.data == NULL || source.name.length > UINT32_MAX ||
            (source.text.length != 0 && source.text.data == NULL) || source.text.length > UINT32_MAX)
            return ta_invalid_request(result, "a source of the request without a name, or with text it does not point to");
        compilation->sources[index] = source;
    }
    for (uint32_t index = 0; index < request->source_count; ++index)
        if (!ta_commonjs_supplied(compilation, program, index))
            return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    /* The compile's own scanner takes what its parses need from the workspace while the scan runs
     * (nothing gives the workspace back below it then), and nothing more once lowering, which gives
     * back what it took, starts. */
    bool own_scanner = compiler == NULL;
    if (own_scanner) compiler = ta_scanner_open(&compilation->arena, 0);
    if (!compiler)
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"parser workspace exhausted", request->entry_source, 0, {0}});
    if (!compiler || !ta_inventory(compilation, program, compiler))
        return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    if (own_scanner) ta_scanner_stop_growing(compiler);
    size_t available = compilation->arena.capacity - compilation->arena.used;
    size_t capacity = available / 4;
    if (capacity > result->image.capacity) capacity = result->image.capacity;
    if (capacity > INT32_MAX) capacity = INT32_MAX;
    if (program->target == TA_TINYSCRIPT_TARGET_WASM) {
        program->code = (ta_buffer){ta_allocate(&compilation->arena, capacity, 1), capacity, 0};
        if (program->code.data == NULL) return TA_TINYSCRIPT_LIMIT;
    }
    program->data = (ta_buffer){ta_allocate(&compilation->arena, capacity, 1), capacity, 0};
    program->arity = compilation->supplied_arguments < TA_SOURCE_PARAMETERS ?
        compilation->supplied_arguments : TA_SOURCE_PARAMETERS;
    if (!program->arity) program->arity = 1;
    if (program->arity < program->scan_arity) program->arity = program->scan_arity;
    if (program->calls_number && program->names_conversion) program->dynamic_visitors = true;
    /* The built-ins' bytecode calls guest callbacks with up to four arguments (a replacer's match, one
     * capture, position and string; flatMap's value, index and array), within the program's width. */
    if ((program->dynamic_visitors || program->extended_visitors) && program->arity < 4) program->arity = 4;
    for (uint32_t i = 0; i < program->function_count; ++i)
        if (program->functions[i].parameter_count > program->arity) program->arity = program->functions[i].parameter_count;
    if (program->arity < compile->arity) program->arity = compile->arity;
    if (!program->data.data) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < compilation->source_count; ++i) { /* A Script's this can be the global object. */
        const ta_source_facts *source = program->sources[i];
        program->families |= source->families;
        if (source->this_value && (program->script_entries || ta_script_source(program, i))) program->families = TA_FAMILY_ALL;
    }
    bool names_proxy = false;
    for (uint32_t i = 0; i < compilation->source_count; ++i) names_proxy = names_proxy || program->sources[i]->names_proxy;
    if (names_proxy && program->arity < 4) program->arity = 4; /* A trap's frame takes up to four arguments. */
    if ((program->dynamic_visitors || program->extended_visitors) && program->arity < 4) program->arity = 4;
    if (!ta_collect_regexes(compilation, program)) return compilation->status ? compilation->status : TA_TINYSCRIPT_LIMIT;
    if (!ta_collect_namespaces(compilation, program)) return compilation->status ? compilation->status : TA_TINYSCRIPT_LIMIT;
    for (ta_module_binding *b = program->bindings; b; b = b->next) {
        if (program->evaluate_modules || b->literal.kind != TA_LITERAL_STRING) continue;
        ta_place at = {compilation, program->sources[b->source], b->source, 0};
        ta_body literals = {.program = program};
        uint32_t offset;
        if (!ta_intern_string((ta_emitter){&at, &literals}, (ta_string_request){.literal = b->literal}, &offset)) return compilation->status;
        b->bits |= offset;
    }
    const ta_tree_unit unit = {compilation, compiler};
    bool lowered = ta_inventory_closures(compilation, program) && ta_size_definitions(program) && ta_analyze_functions(&unit, program) &&
        ta_specialization_plan(compilation, program, &unit) && ta_compile_functions(compilation, program, &unit) &&
        ta_compile_initializers(compilation, program, &unit) &&
        ta_build_dispatch(compilation, &unit, program);
    if (!lowered || (program->dispatch && (!ta_build_descriptor_driver(program) || !ta_build_own_value_driver(program) ||
            !ta_build_iterable_driver(program) || !ta_build_coercion_driver(compilation, program))))
        return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
    if (program->value_uses_full) return TA_TINYSCRIPT_LIMIT;
    if (program->target == TA_TINYSCRIPT_TARGET_WASM) {
        ta_wasm_link_outcome linked = ta_wasm_link(program);
        /* A short allocation or adapter's code buffer uses the ordinary buffer diagnostic below;
         * naming the format's target limit would stop a caller's workspace/image retry. */
        if (linked == TA_WASM_LINK_FULL) return TA_TINYSCRIPT_LIMIT;
        if (linked == TA_WASM_LINK_TARGET_LIMIT) {
            ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){
                "functions and intrinsics exceed the image's 16384 call targets", request->entry_source, 0, {0}});
            return TA_TINYSCRIPT_LIMIT;
        }
        if (linked == TA_WASM_LINK_INVALID) {
            ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){
                "a function's WebAssembly code calls what the image does not define", request->entry_source, 0, {0}});
            return TA_TINYSCRIPT_UNSUPPORTED;
        }
        if (!ta_prune_functions(compilation, program)) return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
        if (!ta_collect_positions(compilation, program)) return TA_TINYSCRIPT_LIMIT;
    } else {
        if (!ta_bc_link(program)) {
            ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){
                "a function's register code calls what the image does not define", request->entry_source, 0, {0}});
            return TA_TINYSCRIPT_UNSUPPORTED;
        }
        if (!ta_prune_functions(compilation, program)) return compilation->status != TA_TINYSCRIPT_OK ? compilation->status : TA_TINYSCRIPT_LIMIT;
        if (!ta_collect_bc_positions(compilation, program)) return TA_TINYSCRIPT_LIMIT;
    }
    if (!ta_emit_namespaces(program)) return TA_TINYSCRIPT_LIMIT;
    ta_image image = {
        .bindings = program->bindings, .binding_count = program->binding_count,
        .flag_count = program->flag_count, .start_function = program->start_function, .module_body = program->module_body,
        .functions = program->functions, .count = program->function_count, .entry_source = request->entry_source,
        .data = {program->data.data, program->data.length}, .debug = request->debug != 0,
        .sources = compilation->sources, .source_count = compilation->source_count, .read = program->wanted,
        .exception_tag = program->exception_tag, .input_memory = program->input_memory, .export_memory = program->export_memory || program->input_memory,
        .own_value_driver = program->own_value_driver ? program->own_value_driver + program->intrinsic_count : 0,
        .iterable_driver = program->iterable_driver ? program->iterable_driver + program->intrinsic_count : 0,
        .coercions = program->coercions,
        .definition_driver = program->definition_driver ? program->definition_driver + program->intrinsic_count : 0,
        .dispatch = program->dispatch ? program->dispatch + program->intrinsic_count + 1u : 0,
        .compact_dispatch = program->compact_dispatch,
        .table_functions = program->table_functions, .table_count = program->table_count, .call_arity = program->arity + 3,
        .imports = program->intrinsics, .import_count = program->intrinsic_count, .layouts = program->layouts,
        .frame_liveness = program->frame_liveness,
        .root_bodies = program->root_bodies,
        .wasm_undefined_global = program->wasm_undefined_global != 0,
        .families = program->families, .regexps = program->regexps, .namespaces = program->namespace_section,
        .positions = program->position_section, .bc_positions = program->bc_position_section,
        .literal_base = program->literal_base, .target = program->target,
        .session_variables = request->session_variables, .session_variable_count = request->session_variable_count,
    };
    if (image.input_memory && image.data.length > TA_INPUT_ADDRESS) return TA_TINYSCRIPT_LIMIT;
    /* A matcher compiled to loads (a regular expression's table) reads fixed addresses of its own
     * memory, which a module sharing the runtime's memory does not own. */
    if (image.input_memory && image.target == TA_TINYSCRIPT_TARGET_WASM) {
        ta_fail(compilation, TA_TINYSCRIPT_UNSUPPORTED, (ta_tinyscript_diagnostic){
            "a regular expression matched by a table needs the image's own memory, which a --target wasm module does not have",
            request->entry_source, 0, {0}});
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
    ta_emit_outcome emitted = ta_emit(&image, &result->image, &compilation->arena);
    if (emitted == TA_EMITTED) return TA_TINYSCRIPT_OK;
    result->image.length = 0;
    if (emitted == TA_EMIT_IMAGE_FULL)
        ta_fail(compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){ta_image_full, request->entry_source, 0, {0}});
    return TA_TINYSCRIPT_LIMIT;
}

/* A compile, with the trees its scans and its lowering keep parsed (lower-tree.h) freed once it ends. */
static ta_tinyscript_status ta_compile_program(const ta_compile_call *compile, ta_program **made)
{
    ta_tree_trees trees = {0};
    ta_tinyscript_status status = ta_compile_parsed(compile, made, &trees);
    ta_tree_release(&trees);
    return status;
}

static ta_tinyscript_status ta_compile_module(const ta_compile_call *compile)
{
    ta_program *program = NULL;
    ta_tinyscript_status status = ta_compile_program(compile, &program);
    ta_tinyscript_diagnostic *diagnostic = &compile->result->diagnostic;
    /* A limit names what ran out (d-no-arbitrary-limits): the image's buffer when a write into the
     * code or data found them full and that buffer bounded them, else the compilation's workspace. */
    if (status == TA_TINYSCRIPT_LIMIT && diagnostic->message == NULL) {
        bool image = program != NULL && program->output_full &&
            (program->code.capacity == compile->result->image.capacity || program->data.capacity == compile->result->image.capacity);
        *diagnostic = (ta_tinyscript_diagnostic){image ? ta_image_full : "compilation workspace exhausted",
            compile->request->entry_source, 0, {0}};
    }
    return status;
}

ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result)
{
    return ta_compile_module(&(ta_compile_call){.compiler = request ? request->compiler : NULL, .request = request,
        .result = result});
}

ta_tinyscript_status ta_compile_resolved(const ta_compile_call *compile)
{
    return ta_compile_module(compile);
}

/* The runtime's one way into the compiler (tools/wasm-runtime/no-compiler.c replaces it). */
ta_tinyscript_status ta_compile_linked(const ta_compile_call *compile)
{
    if (compile->cached == NULL) return ta_compile_module(compile);
    if (*compile->cached == NULL && ta_tinyscript_compiler_init(compile->cached_space, compile->cached) != TA_TINYSCRIPT_OK) {
        *compile->cached = NULL;
        return TA_TINYSCRIPT_LIMIT;
    }
    ta_compile_call call = *compile;
    call.compiler = *compile->cached;
    return ta_compile_module(&call);
}

static bool ta_record_value_use(const ta_body *body, ta_value_use value)
{
    ta_program *program = body->program;
    ta_value_use *use = ta_allocate(program->scratch, sizeof *use, _Alignof(ta_value_use));
    if (use == NULL) {
        program->value_uses_full = true;
        return false;
    }
    value.previous = program->value_uses;
    value.owner = (uint32_t)(body->function - program->functions);
    *use = value;
    program->value_uses = use;
    return true;
}

bool ta_address_definition(const ta_body *body, uint32_t definition)
{
    ta_program *program = body->program;
    if (definition >= program->definitions + program->closure_count) return false;
    program->addressed[definition] = true;
    return ta_record_value_use(body, (ta_value_use){.target = definition});
}

bool ta_address_namespace(const ta_body *body, ta_namespace_plan *plan)
{
    for (uint32_t i = 0; i < plan->count; ++i) {
        uint32_t target = plan->exports[i].function;
        if (target == UINT32_MAX) continue;
        if (target >= body->program->definitions) return false;
        body->program->addressed[target] = true;
    }
    return ta_record_value_use(body, (ta_value_use){.namespace_plan = plan});
}

/* A function whose callers the source's flow knows: every reference calls it by name (new passes
 * its arguments as a call does). */
static bool ta_link_callers_known(const ta_resolved_flow *flow, uint32_t function)
{
    return (flow->escape[function] & ~(uint32_t)TA_ESCAPE_CONSTRUCTED) == 0;
}

static bool ta_link_closed_function(const ta_relation_link *link, uint32_t source, uint32_t function)
{
    return source < link->source_count && function < link->source_function_count[source] &&
        link->closed_resolved[link->source_offset[source] + function];
}

/* The program definition a binding names for good, following stable aliases and imports: the
 * resolved definition a function binding maps to, or the export definition an import resolves to. */
typedef struct {
    const ta_program *program;
    const uint32_t *resolved_definition;
    const uint32_t *source_offset;
    uint32_t function_count;
    uint32_t source;
    const ta_resolved_source *resolved;
    uint32_t binding;
} ta_link_target_request;

static uint32_t ta_link_binding_target(const ta_link_target_request *request)
{
    const ta_resolved_source *resolved = request->resolved;
    if (resolved->binding_count == 0 || request->binding >= resolved->binding_count) return UINT32_MAX;
    uint32_t target = ta_resolve_alias_target(resolved, request->binding);
    if (target == TA_RESOLVE_NONE || target >= resolved->binding_count) return UINT32_MAX;
    const ta_resolved_binding *entry = &resolved->bindings[target];
    const ta_resolved_flow *flow = &resolved->flow;
    if (flow->binding_function != NULL && flow->binding_function[target] != TA_RESOLVE_NONE) {
        uint32_t own = flow->binding_function[target];
        if (own < resolved->function_count) {
            uint32_t definition = request->resolved_definition[request->source_offset[request->source] + own];
            if (definition < request->function_count) return definition;
        }
    }
    if (entry->kind == TA_BIND_IMPORT && resolved->scopes[entry->scope].kind == TA_SCOPE_MODULE) {
        uint32_t definition = ta_callable_definition((ta_callable_source){request->program, request->source, resolved}, target);
        return definition < request->function_count ? definition : UINT32_MAX;
    }
    return UINT32_MAX;
}

/* Sources whose whole export surface a host or a namespace consumer can see. A namespace import
 * whose every use is a resolved static member call does not open every export of its module: the
 * call sites name their definitions directly. Dynamic, computed and deferred imports keep the
 * whole surface open. */
static bool *ta_link_surfaces(const ta_compilation *compilation, const ta_program *program)
{
    uint32_t count = compilation->source_count;
    if (program->computed_imports || program->eval_imports || program->computed_defers ||
        program->dynamic_imports != NULL) return ta_export_surfaces(compilation, program, true);
    bool *reached = ta_export_surfaces(compilation, program, false);
    if (reached == NULL) return NULL;
    ta_arena *scratch = program->scratch;
    bool *namespace_static = ta_allocate(scratch, (size_t)count + 1, 1);
    bool *namespace_dynamic = ta_allocate(scratch, (size_t)count + 1, 1);
    if (namespace_static == NULL || namespace_dynamic == NULL) return NULL;
    ta_zero(namespace_static, (size_t)count + 1);
    ta_zero(namespace_dynamic, (size_t)count + 1);
    for (uint32_t s = 0; s < count; ++s) {
        ta_source_facts *facts = program->sources[s];
        const ta_resolved_source *resolved = facts != NULL && facts->tree_facts != NULL ? &facts->tree_facts->resolved : NULL;
        if (resolved == NULL || resolved->binding_count == 0 || resolved->flow.binding_escape == NULL) continue;
        bool *static_call = ta_allocate(scratch, (size_t)resolved->reference_count + 1, 1);
        if (static_call == NULL) return NULL;
        ta_zero(static_call, (size_t)resolved->reference_count + 1);
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            const ta_resolved_call *edge = &resolved->calls[call];
            if (edge->construct || edge->optional || edge->tagged || edge->direct_eval) continue;
            if (edge->first == edge->end || edge->end > resolved->step_count || edge->reference >= resolved->reference_count) continue;
            if (edge->definition == TA_RESOLVE_NONE) continue;
            static_call[edge->reference] = true;
        }
        for (uint32_t b = 0; b < resolved->binding_count; ++b) {
            const ta_resolved_binding *binding = &resolved->bindings[b];
            if (binding->kind != TA_BIND_IMPORT || resolved->scopes[binding->scope].kind != TA_SCOPE_MODULE) continue;
            const ta_import *item = ta_import_named(program, s, binding->name);
            if (item == NULL || item->binding != binding->start) continue;
            if (item->target >= count || program->namespace_target == NULL || program->namespace_target[item->target] == 0) continue;
            uint32_t target = program->namespace_target[item->target] - 1;
            if (target >= count) continue;
            namespace_static[target] = true;
            uint16_t reasons = resolved->flow.binding_escape[b];
            bool dynamic = binding->exported || (reasons & ~(uint16_t)TA_ESCAPE_VALUE_USE) != 0;
            for (uint32_t r = 0; !dynamic && r < resolved->reference_count; ++r)
                if (resolved->references[r].binding == b && !static_call[r]) dynamic = true;
            if (dynamic) namespace_dynamic[target] = true;
        }
    }
    for (uint32_t s = 0; s < count; ++s) {
        if (program->namespace_module != NULL && program->namespace_module[s] != 0 &&
            (namespace_dynamic[s] || !namespace_static[s])) reached[s] = true;
        if (program->plans != NULL && program->plans[s].deferred && program->plans[s].deferred <= count)
            reached[program->plans[s].deferred - 1] = true;
    }
    bool changed;
    do {
        changed = false;
        for (const ta_export_entry *e = program->exports; e != NULL; e = e->next) {
            if (e->type || e->name.length || e->target >= count || !reached[e->source] || reached[e->target]) continue;
            reached[e->target] = true;
            changed = true;
        }
    } while (changed);
    return reached;
}

/* The source-level caller dependencies of linked relation facts: for each target source, the
 * other sources whose closed calls pass arguments into its functions. */
typedef struct {
    ta_arena *scratch;
    ta_resolved_source *const *sources;
    uint32_t source_count, function_count;
    const bool *closed;
    const uint32_t *definition_source;
    uint32_t **first, **callers;
} ta_link_caller_request;

static bool ta_link_relation_callers(const ta_link_caller_request *request)
{
    uint32_t count = request->source_count;
    uint32_t *counts = ta_allocate(request->scratch, ((size_t)count + 1) * sizeof *counts, _Alignof(uint32_t));
    uint32_t *seen = ta_allocate(request->scratch, ((size_t)count + 1) * sizeof *seen, _Alignof(uint32_t));
    if (counts == NULL || seen == NULL) return false;
    ta_zero(counts, ((size_t)count + 1) * sizeof *counts);
    ta_zero(seen, ((size_t)count + 1) * sizeof *seen);
    uint64_t total = 0;
    for (uint32_t s = 0; s < count; ++s) {
        const ta_resolved_source *resolved = request->sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL || resolved->flow.binding_function == NULL) continue;
        uint32_t stamp = s + 1;
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            uint32_t definition = resolved->calls[call].definition;
            if (definition >= request->function_count || !request->closed[definition]) continue;
            uint32_t target_source = request->definition_source[definition];
            if (target_source >= count || target_source == s || seen[target_source] == stamp) continue;
            seen[target_source] = stamp;
            ++counts[target_source];
            ++total;
        }
    }
    uint32_t *first = ta_allocate(request->scratch, ((size_t)count + 1) * sizeof *first, _Alignof(uint32_t));
    uint32_t *callers = ta_allocate(request->scratch, (size_t)(total + 1) * sizeof *callers, _Alignof(uint32_t));
    uint32_t *at = ta_allocate(request->scratch, ((size_t)count + 1) * sizeof *at, _Alignof(uint32_t));
    if (first == NULL || callers == NULL || at == NULL) return false;
    uint32_t offset = 0;
    for (uint32_t target = 0; target <= count; ++target) {
        first[target] = offset;
        if (target < count) offset += counts[target];
    }
    for (uint32_t target = 0; target < count; ++target) at[target] = first[target];
    ta_zero(seen, ((size_t)count + 1) * sizeof *seen);
    for (uint32_t s = 0; s < count; ++s) {
        const ta_resolved_source *resolved = request->sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL || resolved->flow.binding_function == NULL) continue;
        uint32_t stamp = s + 1;
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            uint32_t definition = resolved->calls[call].definition;
            if (definition >= request->function_count || !request->closed[definition]) continue;
            uint32_t target_source = request->definition_source[definition];
            if (target_source >= count || target_source == s || seen[target_source] == stamp) continue;
            seen[target_source] = stamp;
            callers[at[target_source]++] = s;
        }
    }
    *request->first = first;
    *request->callers = callers;
    return true;
}

bool ta_link_relations(const ta_tree_unit *unit, ta_program *program)
{
    ta_compilation *compilation = unit->compilation;
    if (program->linked || program->script_entries || compilation->trees == NULL) return true;
    uint32_t source_count = compilation->source_count;
    if (source_count == 0 || program->source_capacity < source_count) return true;
    ta_arena *scratch = program->scratch;
    if (scratch == NULL) return true;
    bool any = false;
    for (uint32_t s = 0; s < source_count && !any; ++s) {
        ta_source_facts *facts = program->sources[s];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        any = resolved->relations.sites != NULL && resolved->flow.binding_function != NULL;
    }
    if (!any) return true;
    uint32_t function_count = program->function_count;
    uint32_t *definition_source = ta_allocate(scratch, ((size_t)function_count + 1) * sizeof *definition_source, _Alignof(uint32_t));
    uint32_t *definition_function = ta_allocate(scratch, ((size_t)function_count + 1) * sizeof *definition_function, _Alignof(uint32_t));
    uint32_t *source_function_count = ta_allocate(scratch, ((size_t)source_count + 1) * sizeof *source_function_count, _Alignof(uint32_t));
    uint32_t *source_offset = ta_allocate(scratch, ((size_t)source_count + 1) * sizeof *source_offset, _Alignof(uint32_t));
    ta_resolved_source **resolved_sources = ta_allocate(scratch, ((size_t)source_count + 1) * sizeof *resolved_sources, _Alignof(ta_resolved_source *));
    if (definition_source == NULL || definition_function == NULL || source_function_count == NULL ||
        source_offset == NULL || resolved_sources == NULL) {
        return true;
    }
    uint32_t total_functions = 0;
    for (uint32_t s = 0; s < source_count; ++s) {
        ta_source_facts *facts = program->sources[s];
        ta_resolved_source *resolved = facts != NULL && facts->tree_facts != NULL ? &facts->tree_facts->resolved : NULL;
        resolved_sources[s] = resolved;
        source_offset[s] = total_functions;
        source_function_count[s] = resolved != NULL ? resolved->function_count : 0;
        if (source_function_count[s] > UINT32_MAX - total_functions) {
            return true;
        }
        total_functions += source_function_count[s];
    }
    uint32_t *resolved_definition = ta_allocate(scratch, ((size_t)total_functions + 1) * sizeof *resolved_definition, _Alignof(uint32_t));
    if (resolved_definition == NULL) {
        return true;
    }
    for (uint32_t i = 0; i <= total_functions; ++i) resolved_definition[i] = UINT32_MAX;
    for (uint32_t function = 0; function < function_count; ++function) {
        definition_source[function] = UINT32_MAX;
        definition_function[function] = UINT32_MAX;
        uint32_t s = program->functions[function].source;
        if (s >= source_count || resolved_sources[s] == NULL || resolved_sources[s]->flow.escape == NULL) continue;
        uint32_t own = ta_resolve_find((ta_resolve_table){resolved_sources[s]->functions, resolved_sources[s]->function_count,
            sizeof *resolved_sources[s]->functions}, program->functions[function].text_start);
        if (own == TA_RESOLVE_NONE) continue;
        definition_source[function] = s;
        definition_function[function] = own;
        uint32_t at = source_offset[s] + own;
        uint32_t previous = resolved_definition[at];
        if (previous == UINT32_MAX || (program->functions[previous].rebound && !program->functions[function].rebound))
            resolved_definition[at] = function;
    }
    uint32_t **targets = ta_allocate(scratch, (size_t)source_count * sizeof *targets, _Alignof(uint32_t *));
    bool *predict = ta_allocate(scratch, (size_t)source_count + 1, 1);
    bool *queued = ta_allocate(scratch, (size_t)source_count + 1, 1);
    uint32_t *queue_next = ta_allocate(scratch, ((size_t)source_count + 1) * sizeof *queue_next, _Alignof(uint32_t));
    bool *open = ta_allocate(scratch, (size_t)function_count + 1, 1);
    bool *closed = ta_allocate(scratch, (size_t)function_count + 1, 1);
    bool *eligible = ta_allocate(scratch, (size_t)function_count + 1, 1);
    if (targets == NULL || predict == NULL || queued == NULL || queue_next == NULL || open == NULL || closed == NULL || eligible == NULL) {
        return true;
    }
    ta_zero(predict, (size_t)source_count + 1);
    ta_zero(queued, (size_t)source_count + 1);
    ta_zero(open, (size_t)function_count + 1);
    ta_zero(closed, (size_t)function_count + 1);
    ta_zero(eligible, (size_t)function_count + 1);
    for (uint32_t s = 0; s < source_count; ++s) {
        targets[s] = NULL;
        const ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->flow.binding_function == NULL || resolved->binding_count == 0) continue;
        uint32_t *map = ta_allocate(scratch, ((size_t)resolved->binding_count + 1) * sizeof *map, _Alignof(uint32_t));
        if (map == NULL) {
            return true;
        }
        for (uint32_t b = 0; b <= resolved->binding_count; ++b) map[b] = UINT32_MAX;
        targets[s] = map;
        for (uint32_t b = 0; b < resolved->binding_count; ++b) {
            uint32_t target = ta_link_binding_target(&(ta_link_target_request){program, resolved_definition, source_offset,
                function_count, s, resolved, b});
            map[b] = target;
        }
    }
    bool *reached = ta_link_surfaces(compilation, program);
    if (reached == NULL) {
        return true;
    }
    /* Exports a reached surface can call are open; named imports are followed through the bindings
     * and references below, so a clean re-export or stable alias does not open the function. */
    for (const ta_export_entry *e = program->exports; e != NULL; e = e->next) {
        if (e->type || !e->name.length || e->source >= source_count || !reached[e->source]) continue;
        ta_resolution resolved = ta_resolve_export(program, e->source, e->name);
        if (resolved.kind == TA_RESOLVED_LIMIT) {
            return true;
        }
        uint32_t function = ta_export_definition(program, resolved);
        if (function < function_count) open[function] = true;
    }
    for (uint32_t s = 0; s < source_count; ++s) {
        const ta_resolved_source *resolved = resolved_sources[s];
        const uint32_t *map = targets[s];
        if (resolved == NULL || resolved->flow.binding_function == NULL || map == NULL) continue;
        uint8_t *reference_kind = ta_allocate(scratch, (size_t)resolved->reference_count + 1, 1);
        if (reference_kind == NULL) {
            return true;
        }
        ta_zero(reference_kind, (size_t)resolved->reference_count + 1);
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            const ta_resolved_call *edge = &resolved->calls[call];
            if (edge->first == edge->end && !edge->tagged && !edge->direct_eval && edge->reference < resolved->reference_count)
                reference_kind[edge->reference] |= 1;
        }
        for (uint32_t b = 0; b < resolved->binding_count; ++b) {
            uint32_t alias = resolved->bindings[b].alias;
            if (alias != TA_RESOLVE_NONE && alias < resolved->reference_count) reference_kind[alias] |= 2;
        }
        for (uint32_t b = 0; b < resolved->binding_count; ++b) {
            uint32_t target = map[b];
            if (target >= function_count) continue;
            eligible[target] = true;
            uint16_t reasons = resolved->flow.binding_escape ? resolved->flow.binding_escape[b] : 0;
            if (reasons & ~(uint16_t)(TA_ESCAPE_EXPORTED | TA_ESCAPE_VALUE_USE | TA_ESCAPE_CONSTRUCTED)) open[target] = true;
            if (reached[s] && (resolved->bindings[b].exported || (reasons & TA_ESCAPE_EXPORTED))) open[target] = true;
        }
        for (uint32_t r = 0; r < resolved->reference_count; ++r) {
            if (reference_kind[r] & 3) continue;
            uint32_t binding = resolved->references[r].binding;
            if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count) continue;
            uint32_t target = map[binding];
            if (target < function_count) open[target] = true;
        }
    }
    for (uint32_t function = 0; function < function_count; ++function) {
        if (definition_source[function] == UINT32_MAX) continue;
        const ta_resolved_source *resolved = resolved_sources[definition_source[function]];
        uint16_t reasons = resolved->flow.escape[definition_function[function]];
        if (reasons & ~(uint16_t)(TA_ESCAPE_EXPORTED | TA_ESCAPE_VALUE_USE | TA_ESCAPE_CONSTRUCTED)) open[function] = true;
        if (program->functions[function].exported && reached[definition_source[function]]) open[function] = true;
        closed[function] = eligible[function] && !open[function];
    }
    bool *closed_resolved = ta_allocate(scratch, (size_t)total_functions + 1, 1);
    if (closed_resolved == NULL) {
        return true;
    }
    ta_zero(closed_resolved, (size_t)total_functions + 1);
    for (uint32_t function = 0; function < function_count; ++function)
        if (closed[function] && definition_source[function] != UINT32_MAX)
            closed_resolved[source_offset[definition_source[function]] + definition_function[function]] = true;
    uint32_t *caller_first = NULL, *caller_sources = NULL;
    ta_link_caller_request caller_request = {.scratch = scratch, .sources = resolved_sources,
        .source_count = source_count, .function_count = function_count, .closed = closed,
        .definition_source = definition_source, .first = &caller_first, .callers = &caller_sources};
    if (!ta_link_relation_callers(&caller_request)) {
        return true;
    }
    uint64_t work_limit = 0;
    for (uint32_t s = 0; s < source_count; ++s) {
        const ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL) continue;
        uint64_t part = ta_relation_work_limit((ta_relation_work_counts){resolved->node_count,
            resolved->binding_count, resolved->function_count, resolved->relations.field_count});
        work_limit = part > UINT64_MAX - work_limit ? UINT64_MAX : work_limit + part;
    }
    if (work_limit == 0) work_limit = 1;
    ta_relation_link link = {.compilation = compilation, .scratch = scratch, .source_count = source_count,
        .sources = resolved_sources, .closed = closed, .definition_source = definition_source,
        .definition_function = definition_function, .definition_count = function_count,
        .source_function_count = source_function_count, .source_offset = source_offset,
        .closed_resolved = closed_resolved, .targets = (const uint32_t *const *)targets,
        .predict = predict, .queued = queued, .queue_next = queue_next,
        .queue_head = UINT32_MAX, .queue_tail = UINT32_MAX,
        .work = 0, .work_limit = work_limit, .propagate = true};
    /* A function whose callers the source did not know but which is closed across the linked
     * program takes exactly what its callers pass: clear the unknown its initial pass left. */
    for (uint32_t s = 0; s < source_count; ++s) {
        ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL || resolved->flow.escape == NULL) continue;
        bool cleared = false;
        for (uint32_t function = 0; function < resolved->function_count; ++function) {
            if (!ta_link_closed_function(&link, s, function) || ta_link_callers_known(&resolved->flow, function)) continue;
            for (uint32_t p = 0; p < resolved->relations.parameter_count[function]; ++p) {
                uint32_t binding = resolved->relations.parameters[resolved->relations.parameter_first[function] + p];
                if (binding != TA_RESOLVE_NONE) {
                    resolved->relations.bindings[binding] = (ta_relation_value){0};
                    cleared = true;
                }
            }
        }
        if (cleared) ta_relation_enqueue(&link, s);
    }
    for (uint32_t s = 0; s < source_count; ++s) {
        const ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL || resolved->flow.call_target == NULL) continue;
        for (uint32_t call = 0; call < resolved->call_count; ++call) {
            const ta_resolved_call *edge = &resolved->calls[call];
            uint32_t target = UINT32_MAX;
            if (edge->first == edge->end) {
                if (edge->tagged || edge->direct_eval) continue;
                uint32_t binding = resolved->flow.call_target[call];
                if (binding != TA_RESOLVE_NONE && binding < resolved->binding_count && targets[s] != NULL) target = targets[s][binding];
            } else if (edge->end > edge->first && edge->end <= resolved->step_count) {
                target = edge->definition;
            }
            if (target >= function_count || !closed[target]) continue;
            uint32_t target_source = definition_source[target], target_function = definition_function[target];
            if (target_source == UINT32_MAX || target_function == UINT32_MAX) continue;
            if (target_source != s || !ta_link_callers_known(&resolved->flow, target_function)) {
                ta_relation_enqueue(&link, s);
                break;
            }
        }
    }
    while (link.queue_head != UINT32_MAX) {
        uint32_t s = link.queue_head;
        link.queue_head = link.queue_next[s];
        if (link.queue_head == UINT32_MAX) link.queue_tail = UINT32_MAX;
        link.queued[s] = false;
        ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL) continue;
        if (link.work >= link.work_limit) {
            link.exhausted = true;
            break;
        }
        if (!ta_tree_hold(unit, s)) {
            return false;
        }
        const ta_tree_source *tree = ta_tree_held(unit);
        link.result_grew = false;
        ta_relation_refresh_request refresh = {.compilation = compilation,
            .syntax = tree != NULL ? &tree->syntax : NULL, .source = s, .out = resolved,
            .link = &link, .predict = false};
        if (!ta_relate_refresh(&refresh)) {
            return true;
        }
        if (link.exhausted) break;
        if (link.result_grew && caller_first != NULL) {
            for (uint32_t c = caller_first[s]; c < caller_first[s + 1]; ++c)
                ta_relation_enqueue(&link, caller_sources[c]);
        }
    }
    if (link.exhausted) {
        for (uint32_t s = 0; s < source_count; ++s) {
            ta_resolved_source *resolved = resolved_sources[s];
            if (resolved == NULL || resolved->relations.sites == NULL) continue;
            ta_relate_unknown_all(resolved);
            link.predict[s] = true;
        }
        link.queue_head = link.queue_tail = UINT32_MAX;
    }
    link.propagate = false;
    for (uint32_t s = 0; s < source_count; ++s) {
        if (!predict[s]) continue;
        ta_resolved_source *resolved = resolved_sources[s];
        if (resolved == NULL || resolved->relations.sites == NULL) continue;
        if (!ta_tree_hold(unit, s)) {
            return false;
        }
        const ta_tree_source *tree = ta_tree_held(unit);
        ta_relation_refresh_request refresh = {.compilation = compilation,
            .syntax = tree != NULL ? &tree->syntax : NULL, .source = s, .out = resolved,
            .link = &link, .predict = true};
        if (!ta_relate_refresh(&refresh)) {
            return true;
        }
    }
    return true;
}
