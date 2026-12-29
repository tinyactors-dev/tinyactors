/* The frame of the lowering from the tree (lower-tree.h): the case table the families' rows make,
 * coverage, the walk, names from the resolve pass, and a function's lowering from its tree to its
 * code. Every function is lowered here: one this cannot lower is the compile error "not lowered
 * yet: <construct>". */
#include "lower-tree.h"

/* The walk's stacks, per function lowered, from the arena's top: they begin small and grow as the
 * function needs (ta_tree_frame_room, ta_tree_push), so neither depth nor width has a bound of its
 * own; a workspace too small for them is a LIMIT. The values to begin with: */
enum { TA_TREE_VALUES = 256 };

/* The frame's own rows: what holds code together without being code. */
static const ta_tree_case ta_tree_frame_rows[] = {
    {TA_GRAMMAR_line_comment, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_block_comment, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_html_comment, TA_TREE_OPAQUE, NULL, NULL}, /* A Script's; a module refuses it (binding.c). */
    {TA_GRAMMAR_Space, TA_TREE_OPAQUE, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_LEFT_BRACE, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_RIGHT_BRACE, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_COMMA, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_TOKEN_SEMICOLON, TA_TREE_WALKED, NULL, NULL},
    {TA_GRAMMAR_kw_this, TA_TREE_OPAQUE, NULL, ta_tree_this}, /* lower-tree-module.c; in a function, lower-tree-class.c. */
};
const ta_tree_cases ta_tree_frame_cases = {ta_tree_frame_rows, sizeof ta_tree_frame_rows / sizeof ta_tree_frame_rows[0]};

void ta_tree_case_table(const ta_tree_case **cases)
{
    const ta_tree_cases *families[] = {&ta_tree_frame_cases, &ta_tree_expression_cases, &ta_tree_statement_cases,
                                       &ta_tree_pattern_cases, &ta_tree_function_cases, &ta_tree_class_cases,
                                       &ta_tree_module_cases, &ta_tree_enum_cases};
    for (uint32_t symbol = 0; symbol < TA_GRAMMAR_SYMBOL_COUNT; ++symbol) cases[symbol] = NULL;
    for (size_t family = 0; family < sizeof families / sizeof families[0]; ++family)
        for (uint32_t row = 0; row < families[family]->count; ++row) {
            const ta_tree_case *entry = &families[family]->cases[row];
            if (entry->symbol < TA_GRAMMAR_SYMBOL_COUNT) cases[entry->symbol] = entry;
        }
}

bool ta_tree_covered(const ta_syntax *syntax, const ta_tree_case *const *cases, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)node;
    tinyparse_tree_cursor_storage start = *node;
    uint32_t depth = 0;
    for (;;) {
        ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
        const ta_tree_case *entry = symbol < TA_GRAMMAR_SYMBOL_COUNT ? cases[symbol] : NULL;
        if (entry == NULL || (tinyparse_tree_cursor_flags(cursor) & TINYPARSE_NODE_MISSING)) return false;
        /* The subtree's root is entered whatever its coverage: a symbol opaque where it is nested (a
         * function declaration, whose body is a unit of its own) is walked where it is the root. */
        if ((entry->coverage == TA_TREE_WALKED || depth == 0) && tinyparse_tree_cursor_goto_first_child(cursor)) {
            ++depth;
            continue;
        }
        while (depth != 0 && !tinyparse_tree_cursor_goto_next_sibling(cursor)) {
            tinyparse_tree_cursor_goto_parent(cursor);
            --depth;
        }
        if (depth == 0) {
            *node = start;
            return true;
        }
    }
}

bool ta_tree_covers(const ta_resolved_source *resolved, const ta_tree_case *const *cases)
{
    if (resolved->missing) return false;
    for (uint32_t word = 0; word < sizeof resolved->symbols / sizeof resolved->symbols[0]; ++word)
        for (uint64_t bits = resolved->symbols[word]; bits != 0; bits &= bits - 1) {
            uint32_t symbol = word * 64 + (uint32_t)__builtin_ctzll(bits);
            /* Never entered by a coverage walk: the root, and export, a token only of an export
             * statement, which its case lowers whole. */
            if (cases[symbol] == NULL && symbol != TA_GRAMMAR_program && symbol != TA_GRAMMAR_kw_export) return false;
        }
    return true;
}

/* Whether the symbol is a function that lowers from its tree on its own: a declaration (its
 * definition and its generic entry), a function expression or an arrow (their generic entries). */
static bool ta_tree_function_symbol(ta_grammar_symbol symbol)
{
    return symbol == TA_GRAMMAR_function_declaration || symbol == TA_GRAMMAR_function_expression ||
        symbol == TA_GRAMMAR_arrow_function;
}

/* The start of the case clause of the switch body at body that holds offset: the cursor descends
 * from the root through the nodes that hold offset; UINT32_MAX when none does. */
static uint32_t ta_tree_clause_at(const ta_syntax *syntax, uint32_t body, uint32_t offset)
{
    tinyparse_tree_cursor_storage storage;
    tinyparse_tree_cursor_init(&storage, syntax->tree);
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    bool inside = false;
    for (;;) {
        if (inside) return tinyparse_tree_cursor_start_byte(cursor);
        inside = tinyparse_tree_cursor_start_byte(cursor) == body && ta_symbol(syntax, cursor) == TA_GRAMMAR_switch_body;
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return UINT32_MAX;
        while (tinyparse_tree_cursor_end_byte(cursor) <= offset)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return UINT32_MAX;
        if (tinyparse_tree_cursor_start_byte(cursor) > offset) return UINT32_MAX;
    }
}

/* A let, const or class of a case clause used directly from another clause: whether it is
 * initialized there depends on which case the switch entered. Such a binding is kept in a cell, as a
 * captured one is, whose reads and writes check its dead zone (a ReferenceError before the
 * declaration has run). */
/* A direct eval (eval called by its bare name, no binding of that name in scope) reads and writes
 * the bindings in scope at its call: every binding of the function it is in is kept in a cell, as
 * a captured one is, so the call can hand the cells to the code it compiles (ta_tree_direct_eval_call).
 * Only such functions pay; a program without a direct eval is unchanged. */
static void ta_tree_eval_zones(ta_resolved_source *resolved)
{
    for (uint32_t i = 0; i < resolved->call_count; ++i) {
        const ta_resolved_call *call = &resolved->calls[i];
        if (!call->direct_eval) continue;
        const ta_resolved_reference *reference = &resolved->references[call->reference];
        /* The top level's blocks around the call, its function's too (a block's class whose field
         * initializer evals): their bindings, not the realm's. */
        for (uint32_t binding = 0; binding < resolved->binding_count; ++binding) {
            ta_resolved_scope *scope = &resolved->scopes[resolved->bindings[binding].scope];
            /* A nested eval can reassign a module let through its live binding. Invalidate
             * the original proof here, before lifting and linking aliases or imports. */
            if (scope->kind == TA_SCOPE_MODULE && resolved->bindings[binding].kind == TA_BIND_LET)
                resolved->bindings[binding].assigned = true;
            if (scope->function == TA_RESOLVE_NONE && scope->kind != TA_SCOPE_MODULE &&
                scope->start <= reference->start && reference->start < scope->end)
                resolved->bindings[binding].captured = scope->sees_eval = true;
        }
        if (reference->function == TA_RESOLVE_NONE) continue;
        /* The function and those around it: each keeps its bindings in cells, and each closure on the
         * way captures every name in scope (ta_tree_capture), so the eval reaches them all. */
        for (uint32_t function = reference->function; function != TA_RESOLVE_NONE; function = resolved->functions[function].parent)
            resolved->functions[function].sees_eval = true;
        for (uint32_t binding = 0; binding < resolved->binding_count; ++binding) {
            const ta_resolved_binding *entry = &resolved->bindings[binding];
            const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
            uint32_t owner = scope->function;
            /* A class scope around the call, which no function owns: its name and its private names
             * (linked.c gives the code's own class the caller's cells of these). */
            bool class_scope = scope->kind == TA_SCOPE_CLASS && scope->start <= reference->start && reference->start < scope->end;
            if ((owner != TA_RESOLVE_NONE && resolved->functions[owner].sees_eval) || class_scope) resolved->bindings[binding].captured = true;
        }
    }
}

static void ta_tree_switch_zones(const ta_syntax *syntax, ta_resolved_source *resolved)
{
    for (uint32_t i = 0; i < resolved->reference_count; ++i) {
        uint32_t binding = resolved->references[i].binding;
        if (binding == TA_RESOLVE_NONE) continue;
        ta_resolved_binding *entry = &resolved->bindings[binding];
        const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
        if (entry->captured || scope->symbol != TA_GRAMMAR_switch_body ||
            (entry->kind != TA_BIND_LET && entry->kind != TA_BIND_CONST && entry->kind != TA_BIND_CLASS)) continue;
        uint32_t declared = ta_tree_clause_at(syntax, scope->start, entry->start);
        if (declared == UINT32_MAX || declared != ta_tree_clause_at(syntax, scope->start, resolved->references[i].start))
            entry->captured = true;
    }
}

static bool ta_identifier_byte(uint8_t byte)
{
    return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
        byte == '_' || byte == '$' || byte >= 0x80;
}

/* arguments in a class field's initializer or a static block, or in an arrow within one: an early
 * error (15.7.1, ContainsArguments). The resolve pass gives such an initializer or block the form
 * TA_FORM_NONE. The reference's start, or TA_RESOLVE_NONE. */
static uint32_t ta_tree_class_arguments(const ta_resolved_source *resolved, ta_bytes text)
{
    for (uint32_t i = 0; i < resolved->reference_count; ++i) {
        uint32_t function = resolved->references[i].function, start = resolved->references[i].start, end = start;
        /* An arrow's body, and a method's computed key (before its parameters), are in the context
         * around them. */
        while (function != TA_RESOLVE_NONE && (resolved->functions[function].form == TA_FORM_ARROW ||
               (resolved->functions[function].form == TA_FORM_METHOD && resolved->functions[function].parameters > start)))
            function = resolved->functions[function].parent;
        if (function == TA_RESOLVE_NONE || resolved->functions[function].form != TA_FORM_NONE) continue;
        while (end < text.length && (ta_identifier_byte(text.data[end]) || text.data[end] == '\\' ||
                                     text.data[end] == '{' || text.data[end] == '}')) ++end;
        if (ta_resolve_same_name((ta_bytes){text.data + start, end - start}, ta_text("arguments"))) return start;
    }
    return TA_RESOLVE_NONE;
}

const ta_resolved_source *ta_tree_resolved(const struct ta_tree_facts *facts)
{
    return facts ? &facts->resolved : NULL;
}

ta_ts_annotation **ta_tree_function_results(struct ta_tree_facts *facts, uint32_t count, ta_arena *arena)
{
    if (facts == NULL) return NULL;
    if (facts->function_results == NULL) {
        facts->function_results = ta_allocate(arena, (size_t)count * sizeof *facts->function_results,
            _Alignof(ta_ts_annotation *));
        if (facts->function_results == NULL) return NULL;
        ta_zero(facts->function_results, (size_t)count * sizeof *facts->function_results);
    }
    return facts->function_results;
}

const ta_ts_annotation *ta_tree_function_result(const struct ta_tree_facts *facts, uint32_t function, uint32_t count)
{
    if (facts == NULL || facts->function_results == NULL || function >= count) return NULL;
    return facts->function_results[function];
}

/* A stable alias holds the value its target held, so the target's explicit scalar element
 * contract applies to reads through the alias. ta_resolve_lift has already cleared aliases of
 * written or eval-visible bindings. */
static void ta_tree_element_aliases(ta_resolved_source *resolved)
{
    for (uint32_t index = 0; index < resolved->binding_count; ++index) {
        ta_resolved_binding *binding = &resolved->bindings[index];
        if (binding->element_contract != 0 || binding->alias == TA_RESOLVE_NONE) continue;
        uint32_t target = ta_resolve_alias_target(resolved, index);
        if (target == TA_RESOLVE_NONE || target == index) continue;
        const ta_resolved_binding *source = &resolved->bindings[target];
        if (source->element_contract == 0) continue;
        binding->element_contract = source->element_contract;
        binding->element_optional = source->element_optional;
    }
}

bool ta_tree_scan(const ta_resolve_request *request, ta_source_facts *source)
{
    struct ta_tree_facts *facts = ta_allocate(&request->compilation->arena, sizeof *facts, _Alignof(struct ta_tree_facts));
    source->tree_facts = facts;
    if (facts == NULL) {
        ta_fail(request->compilation, TA_TINYSCRIPT_LIMIT, (ta_tinyscript_diagnostic){"resolve tables exceed workspace", request->source, 0, {0}});
        return false;
    }
    facts->function_results = NULL;
    if (!ta_resolve(request, &facts->resolved) || !ta_tree_enum_scan(request, facts)) return false;
    const char *message;
    uint32_t start = ta_resolve_redeclared(&facts->resolved, &message);
    if (start != TA_RESOLVE_NONE) {
        ta_fail(request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){message, request->source, start, {0}});
        return false;
    }
    start = ta_tree_class_arguments(&facts->resolved, request->compilation->sources[request->source].text);
    if (start != TA_RESOLVE_NONE) {
        ta_fail(request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
            "arguments in a class field initializer or static block", request->source, start, {0}});
        return false;
    }
    if (facts->resolved.lone != 0) {
        ta_fail(request->compilation, TA_TINYSCRIPT_INVALID, (ta_tinyscript_diagnostic){
            "a declaration as the body of a loop, an if or a label", request->source, facts->resolved.lone - 1, {0}});
        return false;
    }
    ta_tree_switch_zones(request->syntax, &facts->resolved);
    ta_tree_eval_zones(&facts->resolved);
    ta_resolve_value_captures(&facts->resolved);
    ta_resolve_lift(&facts->resolved);
    ta_tree_element_aliases(&facts->resolved);
    return ta_resolve_relate(request, &facts->resolved);
}



bool ta_tree_child(const ta_tree_lowering *lowering, ta_grammar_field field, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage child = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
    if (!ta_goto_field(lowering->syntax, cursor, field)) return false;
    /* A comment before the field's node can carry its field (extends, a comment, B): the node is after it. */
    while (ta_trivia_symbol(ta_symbol(lowering->syntax, cursor)))
        if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    *node = child;
    return true;
}

ta_bytes ta_tree_text(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    uint32_t start = tinyparse_tree_cursor_start_byte(cursor), end = tinyparse_tree_cursor_end_byte(cursor);
    if (end > lowering->text.length || start > end) return (ta_bytes){0};
    return (ta_bytes){lowering->text.data + start, end - start};
}

uint32_t ta_tree_site(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    (void)lowering;
    return tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node) + 1u;
}

ta_ir_children ta_tree_values(const ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    return (ta_ir_children){lowering->values + frame->values, lowering->value_count - frame->values};
}

void ta_tree_tables(ta_tree_lowering *lowering, uint8_t *bytes)
{
    lowering->locals = (ta_tree_local *)bytes;
    lowering->taken = (uint32_t *)(bytes + TA_TREE_FIRST_ENTRIES * sizeof(ta_tree_local));
    lowering->local_capacity = lowering->taken_capacity = TA_TREE_FIRST_ENTRIES;
}

/* A table of the walk doubled at the arena's top, its entries copied, as the value stack grows
 * (ta_tree_grow_values); NULL when the workspace has no room. */
void *ta_tree_grow_table(ta_tree_lowering *lowering, ta_tree_growth table)
{
    ta_arena *arena = lowering->program->scratch;
    uint32_t capacity = *table.capacity ? *table.capacity * 2 : TA_TREE_FIRST_ENTRIES;
    void *grown = capacity > *table.capacity ? ta_grow_table(arena, (ta_bytes){table.entries, (size_t)table.count * table.size},
        (size_t)capacity * table.size) : NULL;
    if (grown == NULL) return lowering->ir.failed = lowering->ir.exhausted = true, lowering->outcome = TA_TREE_OUTCOME_LIMIT, NULL;
    *table.capacity = capacity;
    lowering->grown_low = arena->capacity;
    return grown;
}

void ta_tree_frames(ta_tree_lowering *lowering, uint8_t *bytes)
{
    lowering->frame_chunks = (ta_tree_frame **)(bytes + TA_TREE_FRAME_CHUNK * sizeof(ta_tree_frame));
    lowering->frame_chunks[0] = (ta_tree_frame *)bytes;
    lowering->frame_capacity = TA_TREE_FRAME_CHUNK;
    lowering->frame_chunk_capacity = TA_TREE_FIRST_FRAME_CHUNKS;
}

bool ta_tree_frame_room(ta_tree_lowering *lowering)
{
    if (lowering->frame_count < lowering->frame_capacity) return true;
    uint32_t chunks = lowering->frame_capacity / TA_TREE_FRAME_CHUNK;
    if (chunks == lowering->frame_chunk_capacity) {
        ta_tree_frame **table = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->frame_chunks, chunks,
            &lowering->frame_chunk_capacity, sizeof *table});
        if (table == NULL) return false;
        lowering->frame_chunks = table;
    }
    ta_arena *arena = lowering->program->scratch;
    ta_tree_frame *chunk = ta_take_top(arena, TA_TREE_FRAME_CHUNK * sizeof *chunk);
    if (chunk == NULL) return lowering->ir.failed = lowering->ir.exhausted = true, lowering->outcome = TA_TREE_OUTCOME_LIMIT, false;
    lowering->grown_low = arena->capacity;
    lowering->frame_chunks[chunks] = chunk;
    lowering->frame_capacity += TA_TREE_FRAME_CHUNK;
    return true;
}

uint32_t ta_tree_assert_binding(ta_tree_lowering *lowering, uint32_t binding, uint32_t value)
{
    if (value == 0 || binding == TA_RESOLVE_NONE) return value;
    const ta_resolved_binding *entry = &lowering->resolved->bindings[binding];
    if (entry->scalar_contract == 0) return value;
    if (!entry->scalar_optional) return ta_tree_assert_scalar(lowering, value, entry->scalar_contract);
    return ta_tree_assert_optional(lowering, value, entry->scalar_contract);
}

uint32_t ta_tree_assert_optional(ta_tree_lowering *lowering, uint32_t value, uint8_t want)
{
    if (value == 0) return 0;
    ta_ir *ir = &lowering->ir;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_VOID) return ta_ir_box(ir, value, ir->nodes[value].site);
    if (type != TA_DYNAMIC) return ta_tree_assert_scalar(lowering, value, want);
    /* Optional parameters and fields also admit undefined, never null. */
    uint32_t slot = ta_tree_take_temporary(lowering, TA_DYNAMIC);
    if (slot == UINT32_MAX) return 0;
    uint32_t site = ir->nodes[value].site;
    uint32_t keep = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = value});
    uint32_t read = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC});
    uint32_t condition = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_EQ, .type = TA_BOOLEAN,
        .left = read, .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})});
    uint32_t checked = ta_tree_assert_scalar(lowering,
        ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC}), want);
    if (checked == 0) return 0;
    uint32_t choice = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_DYNAMIC, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {(uint32_t[]){ta_ir_local_get(ir,
            (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC})}, 1}}),
        .alternative = ta_ir_else(ir, (ta_ir_else_fields){.body = {(uint32_t[]){ta_ir_box(ir, checked, site)}, 1}})});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {(uint32_t[]){keep, choice}, 2}});
}

bool ta_tree_add_entry(ta_tree_lowering *lowering, ta_tree_local entry)
{
    if (lowering->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering), false;
    if (lowering->local_count == lowering->local_capacity) {
        ta_tree_local *grown = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->locals, lowering->local_count,
            &lowering->local_capacity, sizeof *grown});
        if (grown == NULL) return false;
        lowering->locals = grown;
    }
    lowering->locals[lowering->local_count++] = entry;
    return true;
}

bool ta_tree_keep_slot(ta_tree_lowering *lowering, ta_tree_slots *slots, uint32_t slot)
{
    if (slots->count == slots->capacity) {
        uint32_t *grown = ta_tree_grow_table(lowering, (ta_tree_growth){slots->slots, slots->count, &slots->capacity, sizeof *grown});
        if (grown == NULL) return false;
        slots->slots = grown;
    }
    slots->slots[slots->count++] = slot;
    return true;
}

uint32_t ta_tree_slot(ta_tree_lowering *lowering, uint8_t type)
{
    ta_function *function = lowering->body->function;
    /* The latest of the type: a statement's temporaries come back together and are taken again
     * together by the next, so the search ends near the top. */
    for (uint32_t i = lowering->spare.count; i-- > 0;) {
        uint32_t slot = lowering->spare.slots[i];
        if (ta_local_type(function, slot - function->parameter_count) != type) continue;
        lowering->spare.slots[i] = lowering->spare.slots[--lowering->spare.count];
        return slot;
    }
    if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
    uint32_t slot = function->parameter_count + function->local_count;
    if (!ta_append_local_type(lowering->program->scratch, function, type)) return ta_tree_frame_full(lowering);
    return slot;
}

/* Keeps a temporary the walk took, for its statement to give back (ta_tree_close). */
static void ta_tree_take_entry(ta_tree_lowering *lowering, uint32_t slot)
{
    if (lowering->taken_count == lowering->taken_capacity) {
        uint32_t *grown = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->taken, lowering->taken_count,
            &lowering->taken_capacity, sizeof *grown});
        if (grown == NULL) return;
        lowering->taken = grown;
    }
    lowering->taken[lowering->taken_count++] = slot;
}

/* The value stack doubled at the arena's top, its values copied; the old block stays until the
 * attempt gives the top back, so a view of the values taken before still reads them. */
static bool ta_tree_grow_values(ta_tree_lowering *lowering)
{
    uint32_t *grown = ta_tree_grow_table(lowering, (ta_tree_growth){lowering->values, lowering->value_count,
        &lowering->value_capacity, sizeof *grown});
    if (grown == NULL) return false;
    lowering->values = grown;
    return true;
}

bool ta_tree_push(ta_tree_lowering *lowering, uint32_t node)
{
    if (node == 0 || lowering->ir.failed) return false;
    if (lowering->value_count == lowering->value_capacity && !ta_tree_grow_values(lowering)) return false;
    lowering->values[lowering->value_count++] = node;
    return true;
}

/* The binding the identifier at node refers to or declares: an index, or TA_RESOLVE_NONE. */
static uint32_t ta_tree_binding(const ta_tree_lowering *lowering, uint32_t start, bool declaring)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (declaring)
        return ta_resolve_find((ta_resolve_table){resolved->bindings, resolved->binding_count, sizeof *resolved->bindings}, start);
    uint32_t reference = ta_resolve_find((ta_resolve_table){resolved->references, resolved->reference_count,
                                                            sizeof *resolved->references}, start);
    return reference == TA_RESOLVE_NONE ? TA_RESOLVE_NONE : resolved->references[reference].binding;
}

bool ta_tree_first_token_child(const ta_syntax *syntax, tinyparse_tree_cursor *cursor)
{
    tinyparse_tree_cursor_storage child = *(tinyparse_tree_cursor_storage *)cursor;
    tinyparse_tree_cursor *at = (tinyparse_tree_cursor *)&child;
    if (!tinyparse_tree_cursor_goto_first_child(at)) return false;
    while (ta_trivia_symbol(ta_symbol(syntax, at)))
        if (!tinyparse_tree_cursor_goto_next_sibling(at)) return false;
    *(tinyparse_tree_cursor_storage *)cursor = child;
    return true;
}

uint32_t ta_tree_token_start(const ta_syntax *syntax, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage at = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at;
    while (tinyparse_tree_cursor_goto_first_child(cursor)) {
        while (ta_trivia_symbol(ta_symbol(syntax, cursor)))
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return tinyparse_tree_cursor_end_byte(cursor);
    }
    return tinyparse_tree_cursor_start_byte(cursor);
}

ta_tree_name ta_tree_resolve(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t binding = ta_tree_binding(lowering, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), false);
    if (binding == TA_RESOLVE_NONE) {
        /* A function's own arguments object (10.4.4), or an arrow's, its function's through the cell
         * it captured, unless a binding of that name shadows it. */
        if (!ta_equal(ta_tree_text(lowering, node), ta_text("arguments"))) return (ta_tree_name){0};
        if (lowering->arguments) return (ta_tree_name){TA_TREE_NAME_LOCAL, TA_DYNAMIC, lowering->arguments - 1, 0};
        if (lowering->arguments_cell) return (ta_tree_name){TA_TREE_NAME_CELL, TA_DYNAMIC, lowering->arguments_cell - 1, 0};
        return (ta_tree_name){0};
    }
    return ta_tree_binding_name(lowering, binding);
}

/* The scalar every value of a captured binding's cell meets once it is initialized, which each
 * read checks: its required number or boolean annotation, when every write to it asserts that
 * contract (ta_tree_assert_binding) and its initialization does too. Not a var or an uninitialized
 * let (undefined first), an optional parameter, a name another declaration shares, or a binding a
 * direct eval may assign without the contract. The value itself is read from the cell each time:
 * calls, eval code and suspensions may change it. TA_DYNAMIC for none. */
static uint8_t ta_tree_cell_contract(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    if (binding >= resolved->binding_count) return TA_DYNAMIC;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    uint8_t want = entry->scalar_contract;
    if ((want != TA_NUMBER && want != TA_BOOLEAN) || entry->scalar_optional || entry->pattern || entry->for_head ||
        entry->redeclared) return TA_DYNAMIC;
    const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
    if (scope->function == TA_RESOLVE_NONE || scope->sees_eval || resolved->functions[scope->function].sees_eval) return TA_DYNAMIC;
    if (entry->kind == TA_BIND_PARAMETER || entry->kind == TA_BIND_CONST) return want;
    return entry->kind == TA_BIND_LET && entry->scalar_initializer ? want : TA_DYNAMIC;
}

ta_tree_name ta_tree_binding_name(ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t canonical = ta_resolve_canonical_binding(resolved, binding);
    if (canonical == TA_RESOLVE_NONE) return (ta_tree_name){0};
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    for (uint32_t pass = 0; pass < (entry->redeclared ? 2u : 1u); ++pass) {
        for (uint32_t i = 0; i < lowering->local_count; ++i) {
            ta_tree_local *local = &lowering->locals[i];
            if (local->binding == TA_RESOLVE_NONE) continue;
            bool match = local->binding == binding ||
                (pass != 0 && ta_resolve_canonical_binding(resolved, local->binding) == canonical);
            if (!match) continue;
            if (local->shadow != 0) return (ta_tree_name){TA_TREE_NAME_LOCAL, local->shadow_type, local->shadow - 1, 0};
            if (!local->cell) return (ta_tree_name){TA_TREE_NAME_LOCAL, local->type, local->slot, 0};
            /* A cell's name carries the type of the values it holds: tagged, or its checked contract. */
            if (local->cell_contract == 0) local->cell_contract = ta_tree_cell_contract(lowering, binding);
            return (ta_tree_name){TA_TREE_NAME_CELL, local->cell_contract, local->slot, 0};
        }
    }
    if ((entry->kind != TA_BIND_FUNCTION && entry->kind != TA_BIND_IMPORT) ||
        lowering->resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) return (ta_tree_name){0};
    uint32_t function = ta_callable(lowering->program, lowering->place->source_index, entry->name);
    return function == UINT32_MAX ? (ta_tree_name){0} : (ta_tree_name){TA_TREE_NAME_FUNCTION, 0, function, 0};
}

uint32_t ta_tree_binding_at(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_tree_binding(lowering, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), false);
}

uint32_t ta_callable_definition(ta_callable_source at, uint32_t binding)
{
    const ta_resolved_source *resolved = at.resolved;
    binding = ta_resolve_alias_target(resolved, binding);
    if (binding == TA_RESOLVE_NONE) return UINT32_MAX;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (entry->lifted != 0) return ta_lifted_definition(at.program, at.source, entry);
    if (resolved->scopes[entry->scope].kind != TA_SCOPE_MODULE) return UINT32_MAX;
    if (entry->kind == TA_BIND_IMPORT) {
        const ta_import *imported = ta_import_named(at.program, at.source, entry->name);
        return imported == NULL ? UINT32_MAX : ta_export_definition(at.program, ta_resolve_import(at.program, imported));
    }
    if (entry->kind == TA_BIND_FUNCTION) return ta_callable(at.program, at.source, entry->name);
    return UINT32_MAX;
}

static bool ta_tree_widened(const ta_tree_lowering *lowering, uint32_t binding)
{
    if (lowering->widening->all) return true;
    uint32_t canonical = ta_resolve_canonical_binding(lowering->resolved, binding);
    if (canonical == TA_RESOLVE_NONE) return false;
    for (uint32_t i = 0; i < lowering->widening->count; ++i)
        if (ta_resolve_canonical_binding(lowering->resolved, lowering->widening->bindings[i]) == canonical) return true;
    return false;
}

bool ta_tree_widen(ta_tree_lowering *lowering, uint32_t binding)
{
    ta_tree_widening *widening = lowering->widening;
    binding = ta_resolve_canonical_binding(lowering->resolved, binding);
    if (binding == TA_RESOLVE_NONE || ta_tree_widened(lowering, binding)) return false;
    if (widening->count == TA_TREE_WIDENED) widening->all = true;
    else widening->bindings[widening->count++] = binding;
    widening->asked = true;
    if (lowering->outcome == TA_TREE_OUTCOME_OK) lowering->outcome = TA_TREE_OUTCOME_WIDEN;
    return false;
}

uint8_t ta_tree_result_contract(const ta_tree_lowering *lowering)
{
    const ta_function *source = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
    return source->result_contract;
}

uint32_t ta_tree_assert_result(ta_tree_lowering *lowering, uint32_t value)
{
    const ta_function *source = lowering->body->generic_source ? lowering->body->generic_source : lowering->body->function;
    if (value == 0) return 0;
    if (source->result_contract) return ta_tree_assert_scalar(lowering, value, source->result_contract);
    if (!source->result_optional) return value;
    uint32_t checked = ta_tree_assert_optional(lowering, value, source->result_optional);
    if (checked == 0 || lowering->ir.nodes[checked].type == TA_DYNAMIC) return checked;
    return ta_ir_box(&lowering->ir, checked, lowering->ir.nodes[value].site);
}

uint32_t ta_tree_assert_scalar(ta_tree_lowering *lowering, uint32_t value, uint8_t want)
{
    ta_ir *ir = &lowering->ir;
    if (value == 0 || (want != TA_NUMBER && want != TA_BOOLEAN && want != TA_STRING)) return 0;
    uint8_t type = ir->nodes[value].type;
    if (type == want) return value;
    if (type == TA_IR_NEVER)
        return ta_ir_block(ir, (ta_ir_block_fields){.type = want, .body = {&value, 1}});
    if (type != TA_DYNAMIC) {
        uint32_t steps[2] = {value, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0})};
        /* A typed block supplies a polymorphic result register even though its body traps. */
        return ta_ir_block(ir, (ta_ir_block_fields){.type = want, .body = {steps, 2}});
    }
    uint32_t slot = ta_tree_take_temporary(lowering, TA_DYNAMIC);
    if (slot == UINT32_MAX) return 0;
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC, .value = value});
    uint32_t masked = ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I64_AND, .type = TA_DYNAMIC,
        .left = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC}),
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC,
            .i64 = want == TA_NUMBER ? UINT64_C(0xffffff0000000000) : UINT64_C(0xffffffff00000000)})});
    uint32_t condition = ta_ir_binary(ir, (ta_ir_binary_fields){.type = TA_BOOLEAN,
        .opcode = want == TA_NUMBER ? TA_IR_OP_I64_EQ : TA_IR_OP_I64_NE, .left = masked,
        .right = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.type = TA_DYNAMIC,
            .i64 = ta_tag_prefix(want == TA_NUMBER ? 0 : want)})});
    uint32_t unboxed = ta_ir_unary(ir, (ta_ir_unary_fields){.type = want,
        .opcode = want == TA_NUMBER ? TA_IR_OP_F64_REINTERPRET_I64 : TA_IR_OP_I32_WRAP_I64,
        .operand = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = slot, .type = TA_DYNAMIC})});
    uint32_t trap = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
    uint32_t checked = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = condition,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&trap, 1}})});
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = want,
        .body = {(uint32_t[]){set, checked, unboxed}, 3}});
    if (sequence != 0) ir->nodes[sequence].opcode = TA_IR_ASSERT_SCALAR_MARK;
    return sequence;
}

bool ta_tree_widen_result(ta_tree_lowering *lowering)
{
    if (ta_tree_result_contract(lowering)) return false;
    if (lowering->widening->result) return false;
    lowering->widening->result = true;
    lowering->widening->asked = true;
    if (lowering->outcome == TA_TREE_OUTCOME_OK) lowering->outcome = TA_TREE_OUTCOME_WIDEN;
    return false;
}

uint32_t ta_tree_declared(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    return ta_tree_binding(lowering, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), true);
}

uint32_t ta_tree_declare(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, uint8_t type)
{
    return ta_tree_declare_binding(lowering, ta_tree_binding(lowering, tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)node), true), type);
}

bool ta_tree_redeclare(ta_tree_lowering *lowering, uint32_t binding, uint32_t *slot)
{
    *slot = UINT32_MAX;
    const ta_resolved_source *resolved = lowering->resolved;
    if (binding >= resolved->binding_count) return false;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if (!entry->redeclared) return true;
    uint32_t canonical = entry->canonical;
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        const ta_tree_local *earlier = &lowering->locals[i];
        if (earlier->binding == TA_RESOLVE_NONE ||
            ta_resolve_canonical_binding(resolved, earlier->binding) != canonical) continue;
        /* A parameter owns its cell; a body var or function of its name refers to it later. */
        if (entry->kind == TA_BIND_PARAMETER && resolved->bindings[earlier->binding].kind != TA_BIND_PARAMETER) continue;
        /* A typed parameter redeclared by var or function widens to a tagged local on retry. */
        if (!earlier->cell && earlier->type != TA_DYNAMIC) {
            (void)ta_tree_widen(lowering, canonical);
            return false;
        }
        if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = earlier->slot, .type = earlier->type, .cell = earlier->cell,
            .by_value = earlier->by_value})) return false;
        *slot = earlier->slot;
        return true;
    }
    return true;
}

uint32_t ta_tree_declare_binding(ta_tree_lowering *lowering, uint32_t binding, uint8_t type)
{
    if (binding == TA_RESOLVE_NONE) return UINT32_MAX;
    if (lowering->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
    const ta_resolved_source *resolved = lowering->resolved;
    uint32_t canonical = ta_resolve_canonical_binding(resolved, binding);
    if (canonical == TA_RESOLVE_NONE) return UINT32_MAX;
    const ta_resolved_binding *entry = &resolved->bindings[canonical];
    if (entry->captured || resolved->scopes[entry->scope].function != lowering->function) return UINT32_MAX;
    uint32_t again;
    if (!ta_tree_redeclare(lowering, binding, &again)) return UINT32_MAX;
    if (again != UINT32_MAX) return again;
    /* The first of several declarations holds whatever each assigns: two functions, a function and a var. */
    if (ta_tree_widened(lowering, binding) || entry->redeclared) type = TA_DYNAMIC;
    /* A slot a scope or a statement gave back, of the type. */
    uint32_t slot = ta_tree_slot(lowering, type);
    if (slot == UINT32_MAX) return slot;
    if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = canonical, .slot = slot, .type = type})) return UINT32_MAX;
    if (canonical != binding && !ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = slot, .type = type})) return UINT32_MAX;
    return slot;
}

/* A case refused at node: kept for the error when it is the first. */
static bool ta_tree_refuse(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (!lowering->has_refused) {
        lowering->refused = *node;
        lowering->has_refused = true;
    }
    return false;
}

/* The first message a case refused with stands: kept for ta_tree_function; true when it is this one. */
static bool ta_tree_message(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const char *message)
{
    if (lowering->early != NULL) return false;
    lowering->refused = *node;
    lowering->has_refused = true;
    lowering->early = message;
    return true;
}

bool ta_tree_early_error(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const char *message)
{
    if (ta_tree_message(lowering, node, message)) {
        lowering->early_status = TA_TINYSCRIPT_INVALID;
        lowering->outcome = TA_TREE_OUTCOME_EARLY;
    }
    return false;
}

bool ta_tree_eval_code(const ta_tree_lowering *lowering, bool through_arrows)
{
    const ta_wrapped_function *wrapped = &lowering->compilation->wrapped;
    if (!wrapped->eval || lowering->place->source_index != 0) return false;
    uint32_t function = lowering->function;
    while (through_arrows && function != TA_RESOLVE_NONE && lowering->resolved->functions[function].form == TA_FORM_ARROW)
        function = lowering->resolved->functions[function].parent;
    return function != TA_RESOLVE_NONE && lowering->resolved->functions[function].start == wrapped->function_start;
}

/* Whether the directive prologue of the text from at to end holds "use strict" (11.2.1): string
 * literals each ended by a semicolon or a line break, with spaces and comments between. */
static bool ta_tree_strict_directive(ta_bytes text, size_t at, size_t end)
{
    for (;;) {
        while (at < end) { /* Spaces, line breaks and comments. */
            uint8_t byte = text.data[at];
            if (byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r' || byte == ';') { ++at; continue; }
            if (byte == '/' && at + 1 < end && text.data[at + 1] == '/') {
                while (at < end && text.data[at] != '\n') ++at;
                continue;
            }
            if (byte == '/' && at + 1 < end && text.data[at + 1] == '*') {
                at += 2;
                while (at + 1 < end && !(text.data[at] == '*' && text.data[at + 1] == '/')) ++at;
                at += 2;
                continue;
            }
            break;
        }
        if (at >= end || (text.data[at] != '"' && text.data[at] != '\'')) return false;
        uint8_t quote = text.data[at];
        size_t close = at + 1;
        while (close < end && text.data[close] != quote && text.data[close] != '\\' && text.data[close] != '\n') ++close;
        if (close >= end || text.data[close] != quote) return false; /* An escape: no "use strict" directive. */
        if (ta_equal((ta_bytes){text.data + at + 1, close - at - 1}, ta_text("use strict"))) return true;
        at = close + 1;
    }
}

bool ta_tree_sloppy_this(const ta_tree_lowering *lowering)
{
    const ta_wrapped_function *wrapped = &lowering->compilation->wrapped;
    /* Only what Function and its kin make: tinyscript:compiler's compile is strict, as ahead of time. */
    if (!wrapped->sloppy_this || lowering->place->source_index != 0) return false;
    uint32_t function = lowering->function;
    while (function != TA_RESOLVE_NONE && lowering->resolved->functions[function].form == TA_FORM_ARROW)
        function = lowering->resolved->functions[function].parent;
    if (function == TA_RESOLVE_NONE || lowering->resolved->functions[function].start != wrapped->function_start) return false;
    return !ta_tree_strict_directive(lowering->text, wrapped->body_open + 1, wrapped->body_close);
}

bool ta_tree_unsupported(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node, const char *message)
{
    if (ta_tree_message(lowering, node, message)) {
        lowering->early_status = TA_TINYSCRIPT_UNSUPPORTED;
        lowering->outcome = TA_TREE_OUTCOME_UNSUPPORTED;
    }
    return false;
}

ta_tree_outcome ta_tree_classify_failure(const ta_tree_lowering *lowering)
{
    if (lowering->ir.exhausted || lowering->program->output_full ||
        (lowering->body->function && lowering->body->function->frame_full))
        return TA_TREE_OUTCOME_LIMIT;
    if (lowering->early != NULL) {
        if (lowering->early_status == TA_TINYSCRIPT_LIMIT) return TA_TREE_OUTCOME_LIMIT;
        if (lowering->early_status == TA_TINYSCRIPT_UNSUPPORTED) return TA_TREE_OUTCOME_UNSUPPORTED;
        return TA_TREE_OUTCOME_EARLY;
    }
    if (lowering->widening != NULL && lowering->widening->asked) return TA_TREE_OUTCOME_WIDEN;
    if (lowering->outcome != TA_TREE_OUTCOME_OK) return lowering->outcome;
    return TA_TREE_OUTCOME_BUG;
}

bool ta_tree_report(const ta_place *reader, const ta_tree_lowering *lowering)
{
    if (lowering->early_status == TA_TINYSCRIPT_INVALID) return ta_early_error(reader, lowering->early);
    if (lowering->early_status == TA_TINYSCRIPT_LIMIT) return ta_limit(reader, lowering->early);
    return ta_error(reader, lowering->early);
}

uint32_t ta_tree_frame_full(ta_tree_lowering *lowering)
{
    if (lowering->frame_count && ta_tree_message(lowering, &(*ta_tree_frame_at(lowering, lowering->frame_count - 1)).node,
            TA_TREE_FRAME_FULL)) {
        lowering->early_status = TA_TINYSCRIPT_LIMIT;
        lowering->outcome = TA_TREE_OUTCOME_LIMIT;
    }
    return UINT32_MAX;
}

uint32_t ta_tree_completion_write(ta_tree_lowering *lowering, uint32_t value)
{
    ta_ir *ir = &lowering->ir;
    uint8_t type = value ? ir->nodes[value].type : TA_VOID;
    if (value == 0 || type == TA_IR_NEVER) return value;
    uint32_t undefined = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
    if (type == TA_VOID) /* A statement of no value (a call of a function returning nothing): undefined after it. */
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {(uint32_t[]){value,
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->completion, .variable = TA_DYNAMIC, .value = undefined})}, 2}});
    bool scalar = type == TA_NUMBER || type == TA_STRING || type == TA_BOOLEAN || type == TA_DYNAMIC || type == TA_NULL;
    if (!scalar && (value = ta_ir_box(ir, value, ir->nodes[value].site)) == 0) return 0;
    return ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->completion, .variable = TA_DYNAMIC, .value = value});
}

/* The statements that start their completion value again (13.6.7, 14.7.1.1, 14.12.4, 14.15.3): if,
 * the loops, switch, try and catch, which are undefined when nothing in them gives a value. */
static bool ta_tree_completion_reset(uint16_t symbol)
{
    return symbol == TA_GRAMMAR_if_statement || symbol == TA_GRAMMAR_while_statement || symbol == TA_GRAMMAR_do_statement ||
        symbol == TA_GRAMMAR_for_statement || symbol == TA_GRAMMAR_switch_statement || symbol == TA_GRAMMAR_try_statement ||
        symbol == TA_GRAMMAR_catch_clause;
}

uint32_t ta_tree_take_temporary(ta_tree_lowering *lowering, uint8_t type)
{
    uint32_t slot = ta_tree_slot(lowering, type);
    if (slot != UINT32_MAX) ta_tree_take_entry(lowering, slot);
    return slot;
}

/* Whether a planned call's result component matches its private variant and a consumer the
 * lowering supports. Non-result plans are compatible when the variant has no result shape. */
bool ta_tree_result_compatible(const ta_tree_lowering *lowering, const ta_call_specialization *plan,
                               const ta_function *variant)
{
    if (lowering == NULL || lowering->program == NULL || plan == NULL || variant == NULL) return false;
    const ta_program *program = lowering->program;
    if (plan->variant >= program->function_count || &program->functions[plan->variant] != variant) return false;
    const ta_specialization_variant *spec = variant->specialization;
    if (spec == NULL) return false;
    bool result = (plan->flags & TA_SPECIALIZATION_RESULT) != 0;
    if ((variant->result_shape != NULL) != result) return false;
    if (!result) return true;
    const ta_ir_result_shape *shape = variant->result_shape;
    if (shape->count < 2 || shape->count > TA_LITERAL_FIELDS || spec->result.count != shape->count) return false;
    for (uint32_t at = 0; at < shape->count; ++at)
        if (spec->result.types[at] != shape->types[at]) return false;
    if (plan->result.consumer == TA_SPECIALIZATION_CONSUMER_RETURN) {
        const ta_ir_result_shape *caller = lowering->body->function->result_shape;
        if (caller == NULL || caller->count != shape->count || plan->result.consumed != shape->count) return false;
        for (uint32_t at = 0; at < shape->count; ++at)
            if (caller->types[at] != shape->types[at]) return false;
        return true;
    }
    if (plan->result.consumer != TA_SPECIALIZATION_CONSUMER_DESTRUCTURE &&
        plan->result.consumer != TA_SPECIALIZATION_CONSUMER_MEMBER_READ &&
        plan->result.consumer != TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ) return false;
    if (plan->result.consumed == 0 || plan->result.consumed > shape->count) return false;
    if (plan->result.consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ && spec->result.layout == NULL)
        return false;
    for (uint32_t at = 0; at < plan->result.consumed; ++at)
        if (plan->result.fields[at] >= shape->count) return false;
    if (plan->result.member >= shape->count) return false;
    return true;
}

/* Whether a frame opens a statement list a declaration directly in it dominates the statements
 * after it in, or a classic for whose initializer runs before every condition, body and update. */
static bool ta_tree_result_statement_list(uint16_t symbol)
{
    return symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_program ||
        symbol == TA_GRAMMAR_switch_case || symbol == TA_GRAMMAR_switch_default;
}

/* The alias binding a LOCAL_MEMBER_READ call at the current site declares, when the declaration
 * provably dominates every read of the binding. The call's variable declarator must be a direct
 * statement of an enclosing statement list (or a classic for's initializer), and every reference
 * must be in the same function, after the initializer, and inside that owner's range: a read in
 * another branch, loop, case, clause or a var declaration that may not run is refused, as is a
 * slot reused by a later local. TA_RESOLVE_NONE when not proven. */
uint32_t ta_tree_result_alias(const ta_tree_lowering *lowering)
{
    if (lowering == NULL || lowering->resolved == NULL) return TA_RESOLVE_NONE;
    uint32_t declarator = UINT32_MAX;
    bool call_tail = false;
    for (uint32_t at = lowering->frame_count; at-- > 0;) {
        const ta_tree_frame *frame = ta_tree_frame_at(lowering, at);
        if (frame->symbol == TA_GRAMMAR_variable_declarator) {
            declarator = at;
            break;
        }
        if (frame->symbol == TA_GRAMMAR_call_tail) call_tail = true;
        else if (frame->symbol != TA_GRAMMAR_member_or_call) return TA_RESOLVE_NONE;
    }
    if (declarator == UINT32_MAX || !call_tail || declarator < 2) return TA_RESOLVE_NONE;
    const ta_tree_frame *declarator_frame = ta_tree_frame_at(lowering, declarator);
    const ta_tree_frame *declaration = ta_tree_frame_at(lowering, declarator - 1);
    if (declaration->symbol != TA_GRAMMAR_variable_declaration &&
        declaration->symbol != TA_GRAMMAR_variable_declaration_noterm &&
        declaration->symbol != TA_GRAMMAR_lexical_declaration &&
        declaration->symbol != TA_GRAMMAR_lexical_declaration_noterm) return TA_RESOLVE_NONE;
    const ta_tree_frame *scope = ta_tree_frame_at(lowering, declarator - 2);
    tinyparse_tree_cursor_storage owner = scope->node;
    if (!ta_tree_result_statement_list(scope->symbol)) {
        if (scope->symbol != TA_GRAMMAR_for_classic || declarator < 3) return TA_RESOLVE_NONE;
        const ta_tree_frame *loop = ta_tree_frame_at(lowering, declarator - 3);
        if (loop->symbol != TA_GRAMMAR_for_statement) return TA_RESOLVE_NONE;
        owner = loop->node;
    }
    tinyparse_tree_cursor_storage name = declarator_frame->node;
    if (!ta_tree_child(lowering, TA_GRAMMAR_FIELD_name, &name)) return TA_RESOLVE_NONE;
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&name) == TA_GRAMMAR_binding_target &&
        !ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&name)) return TA_RESOLVE_NONE;
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&name) != TA_GRAMMAR_identifier) return TA_RESOLVE_NONE;
    uint32_t binding = ta_tree_declared(lowering, &name);
    const ta_resolved_source *resolved = lowering->resolved;
    if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count) return TA_RESOLVE_NONE;
    const ta_resolved_binding *entry = &resolved->bindings[binding];
    if ((entry->kind != TA_BIND_CONST && entry->kind != TA_BIND_LET && entry->kind != TA_BIND_VAR) ||
        entry->pattern || entry->for_head || entry->captured || entry->assigned || entry->redeclared ||
        entry->exported || entry->enumeration || entry->initializer_end == 0 ||
        resolved->scopes[entry->scope].function != lowering->function) return TA_RESOLVE_NONE;
    uint32_t owner_start = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&owner);
    uint32_t owner_end = tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)&owner);
    if (entry->start < owner_start || entry->initializer_end > owner_end) return TA_RESOLVE_NONE;
    uint32_t references = 0;
    for (uint32_t at = 0; at < resolved->reference_count; ++at) {
        const ta_resolved_reference *reference = &resolved->references[at];
        if (reference->binding != binding) continue;
        if (reference->function != lowering->function || !reference->after_initializer) return TA_RESOLVE_NONE;
        if (reference->start < entry->initializer_end || reference->start < owner_start ||
            reference->start >= owner_end) return TA_RESOLVE_NONE;
        ++references;
    }
    return references != 0 ? binding : TA_RESOLVE_NONE;
}

/* Emits a private multi-result call, wraps it in any argument snapshot steps, and registers its
 * lane locals for the planned member-read or destructuring consumer. The arguments are only
 * read; on a decline the caller's ordinary call path still owns them unchanged. */
uint32_t ta_tree_result_call(const ta_tree_result_call_request *request)
{
    if (request == NULL || request->lowering == NULL || request->plan == NULL || request->variant == NULL) return 0;
    ta_tree_lowering *lowering = request->lowering;
    ta_program *program = lowering->program;
    const ta_call_specialization *plan = request->plan;
    const ta_specialization_variant *variant = request->variant;
    if (plan->variant >= program->function_count) return 0;
    const ta_function *callee = &program->functions[plan->variant];
    if (!ta_tree_result_compatible(lowering, plan, callee)) return 0;
    uint32_t binding = plan->result.consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ ?
        request->binding : TA_RESOLVE_NONE;
    if (plan->result.consumer == TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ &&
        (lowering->resolved == NULL || binding == TA_RESOLVE_NONE || binding >= lowering->resolved->binding_count)) return 0;
    const ta_ir_result_shape *shape = callee->result_shape;
    if (request->arguments.count != variant->parameter_count) return 0;
    if (request->arguments.count + shape->count > TA_MAX_PARAMETERS + TA_LITERAL_FIELDS) return 0;
    uint32_t slots[TA_LITERAL_FIELDS];
    for (uint32_t at = 0; at < shape->count; ++at) {
        uint32_t slot = ta_tree_slot(lowering, shape->types[at]);
        if (slot == UINT32_MAX ||
            !ta_tree_add_entry(lowering, (ta_tree_local){.binding = TA_RESOLVE_NONE, .slot = slot,
                .type = shape->types[at]})) return 0;
        slots[at] = slot;
    }
    if (lowering->ir.failed) return 0;
    uint32_t items[TA_MAX_PARAMETERS + TA_LITERAL_FIELDS];
    uint32_t count = request->arguments.count;
    for (uint32_t at = 0; at < count; ++at) {
        items[at] = request->arguments.nodes[at];
        if (items[at] == 0) return 0;
    }
    for (uint32_t at = 0; at < shape->count; ++at) {
        items[count + at] = ta_ir_local_target(&lowering->ir, (ta_ir_local_target_fields){
            .local = slots[at], .variable = shape->types[at], .site = request->site});
        if (items[count + at] == 0) return 0;
    }
    uint32_t call = ta_ir_call_multi(&lowering->ir, (ta_ir_call_multi_fields){
        .definition = plan->variant, .site = request->site, .items = {items, count + shape->count}});
    if (call == 0) return 0;
    uint32_t value = call;
    if (request->snapshot != NULL && request->snapshot->step_count != 0) {
        value = ta_argument_snapshot_wrap(&(ta_argument_snapshot_wrap_request){
            lowering, request->snapshot, call, request->site});
        if (value == 0) return 0;
    }
    if (lowering->multi_result_count == lowering->multi_result_capacity) {
        ta_tree_multi_result *grown = ta_tree_grow_table(lowering,
            (ta_tree_growth){lowering->multi_results, lowering->multi_result_count,
                &lowering->multi_result_capacity, sizeof *grown});
        if (grown == NULL) return 0;
        lowering->multi_results = grown;
    }
    ta_tree_multi_result *entry = &lowering->multi_results[lowering->multi_result_count++];
    *entry = (ta_tree_multi_result){.value = value, .site = request->site, .count = shape->count,
        .layout = variant->result.layout, .binding = binding, .consumer = plan->result.consumer,
        .consumed = plan->result.consumed, .member = plan->result.member};
    for (uint32_t at = 0; at < shape->count; ++at) {
        entry->types[at] = shape->types[at];
        entry->slots[at] = slots[at];
    }
    for (uint32_t at = 0; at < plan->result.consumed && at < TA_LITERAL_FIELDS; ++at)
        entry->fields[at] = plan->result.fields[at];
    return value;
}

const ta_tree_multi_result *ta_tree_multi_result_at(const ta_tree_lowering *lowering, uint32_t value)
{
    if (lowering == NULL || value == 0) return NULL;
    for (uint32_t at = lowering->multi_result_count; at-- > 0;)
        if (lowering->multi_results[at].value == value) return &lowering->multi_results[at];
    return NULL;
}

/* A member call's effect sequence wraps the call; the pending result now names the wrapper so
 * the planned consumer finds it. */
void ta_tree_multi_result_revalue(ta_tree_lowering *lowering, uint32_t value, uint32_t wrapped)
{
    if (lowering == NULL || value == 0 || wrapped == 0) return;
    for (uint32_t at = lowering->multi_result_count; at-- > 0;)
        if (lowering->multi_results[at].value == value) {
            lowering->multi_results[at].value = wrapped;
            return;
        }
}

uint32_t ta_tree_multi_result_lane(ta_tree_lowering *lowering, const ta_tree_multi_result *result, uint32_t ordinal)
{
    if (lowering == NULL || result == NULL || ordinal >= result->count) return 0;
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){
        .local = result->slots[ordinal], .type = result->types[ordinal]});
}

/* Whether a declaration keeps what it holds past its end: a using or await using declaration, whose
 * resources are disposed of when its block ends. */
bool ta_tree_keeps_resources(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    if (ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)node) != TA_GRAMMAR_lexical_declaration) return false;
    tinyparse_tree_cursor_storage first = *node;
    if (!ta_tree_first_token_child(lowering->syntax, (tinyparse_tree_cursor *)&first)) return true;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)&first);
    return symbol == TA_GRAMMAR_kw_using || symbol == TA_GRAMMAR_kw_await;
}

/* Whether a frame's statement gives back its temporaries when it closes: an expression, return,
 * throw or compound statement of a statement list, a let, const or var declaration there (not using)
 * or an export, whose temporaries nothing after it reads (its bindings are locals or module bindings). */
static bool ta_tree_statement_scoped(const ta_tree_lowering *lowering)
{
    if (lowering->frame_count < 2) return false;
    const ta_tree_frame *frame = &(*ta_tree_frame_at(lowering, lowering->frame_count - 1));
    uint16_t symbol = frame->symbol;
    uint16_t parent = (*ta_tree_frame_at(lowering, lowering->frame_count - 2)).symbol;
    bool declaration = (symbol == TA_GRAMMAR_lexical_declaration || symbol == TA_GRAMMAR_variable_declaration) &&
        !ta_tree_keeps_resources(lowering, &frame->node);
    /* An export of a declaration or a value at a module's top: the same, its bindings module bindings. */
    bool exported = symbol == TA_GRAMMAR_export_statement;
    /* A compound statement's temporaries (a loop's iterator, a try's completion) are dead after it,
     * as an expression statement's are; a using declaration's are kept for its disposal. */
    return (symbol == TA_GRAMMAR_expression_statement || symbol == TA_GRAMMAR_return_statement ||
            symbol == TA_GRAMMAR_throw_statement || symbol == TA_GRAMMAR_if_statement ||
            symbol == TA_GRAMMAR_for_statement || symbol == TA_GRAMMAR_while_statement ||
            symbol == TA_GRAMMAR_do_statement || symbol == TA_GRAMMAR_try_statement ||
            symbol == TA_GRAMMAR_switch_statement || symbol == TA_GRAMMAR_labeled_statement ||
            symbol == TA_GRAMMAR_statement_block || declaration || exported) &&
        (parent == TA_GRAMMAR_statement_block || parent == TA_GRAMMAR_program || parent == TA_GRAMMAR_switch_case ||
         parent == TA_GRAMMAR_switch_default);
}

/* Whether a node has an operator child: a chain node the parser keeps around one operand that a
 * comment precedes (a || // why\n b keeps one around b) has none. */
bool ta_tree_has_operator(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_storage operator = *node;
    return ta_tree_child(lowering, TA_GRAMMAR_FIELD_operator, &operator);
}

/* Commas and logical operators separate operands. Only the last inherits the enclosing use. */
static bool ta_tree_later_operand(const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *child)
{
    tinyparse_tree_cursor_storage next = *child;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&next;
    while (tinyparse_tree_cursor_goto_next_sibling(cursor)) {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (ta_trivia_symbol(symbol) || symbol == TA_GRAMMAR_TOKEN_COMMA ||
            ta_field(lowering->syntax, cursor) == TA_GRAMMAR_FIELD_operator) continue;
        return true;
    }
    return false;
}

/* What the parent frame does with this child's value (ta_tree_use). A transparent wrapper passes the
 * parent's use through; a condition consumer asks only for truth; a dropped operand asks for nothing;
 * every other consumer observes the value. */
static uint8_t ta_tree_use_child(const ta_tree_lowering *lowering, const ta_tree_frame *parent,
                                 const tinyparse_tree_cursor_storage *child)
{
    const ta_syntax *syntax = lowering->syntax;
    ta_grammar_symbol symbol = parent->symbol;
    ta_grammar_field field = ta_field(syntax, (const tinyparse_tree_cursor *)child);
    switch (symbol) {
    case TA_GRAMMAR_parenthesized_expression:
    case TA_GRAMMAR_type_assertion:
        return parent->use;
    case TA_GRAMMAR_expression_statement:
        return lowering->completes ? TA_TREE_USE_VALUE : TA_TREE_USE_DISCARD;
    case TA_GRAMMAR_if_statement:
    case TA_GRAMMAR_while_statement:
    case TA_GRAMMAR_do_statement:
        return field == TA_GRAMMAR_FIELD_condition ? TA_TREE_USE_CONDITION : TA_TREE_USE_VALUE;
    case TA_GRAMMAR_ternary_expression:
        return field == TA_GRAMMAR_FIELD_condition ? TA_TREE_USE_CONDITION : parent->use;
    case TA_GRAMMAR_prefixed_unary_expression:
        if (parent->state[0] == TA_GRAMMAR_TOKEN_EXCLAMATION) return TA_TREE_USE_CONDITION;
        if (parent->state[0] == TA_GRAMMAR_kw_void) return TA_TREE_USE_DISCARD;
        return TA_TREE_USE_VALUE;
    case TA_GRAMMAR_expression_sequence:
        return ta_tree_later_operand(lowering, child) ? TA_TREE_USE_DISCARD : parent->use;
    case TA_GRAMMAR_logical_and_expression:
    case TA_GRAMMAR_logical_or_expression:
    case TA_GRAMMAR_nullish_expression: {
        if (!ta_tree_has_operator(lowering, &parent->node)) return parent->use;
        bool last = !ta_tree_later_operand(lowering, child);
        if (symbol == TA_GRAMMAR_nullish_expression) {
            if (parent->use == TA_TREE_USE_VALUE || !last) return TA_TREE_USE_VALUE;
            return parent->use;
        }
        if (parent->use == TA_TREE_USE_CONDITION) return TA_TREE_USE_CONDITION;
        if (parent->use == TA_TREE_USE_DISCARD) return last ? TA_TREE_USE_DISCARD : TA_TREE_USE_CONDITION;
        return TA_TREE_USE_VALUE;
    }
    case TA_GRAMMAR_for_classic:
        return parent->state[0] == 1 ? TA_TREE_USE_CONDITION : TA_TREE_USE_DISCARD;
    case TA_GRAMMAR_relational_expression:
        return ta_tree_has_operator(lowering, &parent->node) ? TA_TREE_USE_VALUE : parent->use;
    default:
        return TA_TREE_USE_VALUE;
    }
}

/* Enters the node: a frame for it, and its case's enter. */
static bool ta_tree_open(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
    const ta_tree_case *entry = symbol < TA_GRAMMAR_SYMBOL_COUNT ? lowering->cases[symbol] : NULL;
    if (!ta_tree_frame_room(lowering)) return false;
    if (entry == NULL) return ta_tree_refuse(lowering, node);
    uint8_t use = lowering->frame_count != 0 ?
        ta_tree_use_child(lowering, ta_tree_frame_at(lowering, lowering->frame_count - 1), node) : TA_TREE_USE_VALUE;
    /* A for-of's body that is no block, under a using head: a block frame first, which walks it. */
    if (ta_tree_using_body(lowering, node)) {
        ta_tree_frame *block = &(*ta_tree_frame_at(lowering, lowering->frame_count++));
        *block = (ta_tree_frame){.node = *node, .values = lowering->value_count, .symbol = TA_GRAMMAR_statement_block,
            .use = TA_TREE_USE_VALUE, .visit = TA_TREE_SELF, .taken = lowering->taken_count};
        return ta_tree_using_scope_enter(lowering, block) || ta_tree_refuse(lowering, node);
    }
    ta_tree_frame *frame = &(*ta_tree_frame_at(lowering, lowering->frame_count++));
    *frame = (ta_tree_frame){.node = *node, .values = lowering->value_count, .symbol = (uint16_t)symbol,
        .use = use, .visit = entry->coverage == TA_TREE_OPAQUE ? TA_TREE_NONE : TA_TREE_CHILDREN,
        .taken = lowering->taken_count};
    return entry->enter == NULL || entry->enter(lowering, frame) || ta_tree_refuse(lowering, node);
}

/* Whether a frame's node opens a block or catch scope (resolve.c's ta_opens). */
static bool ta_tree_block_scope(uint16_t symbol)
{
    return symbol == TA_GRAMMAR_statement_block || symbol == TA_GRAMMAR_catch_clause ||
        symbol == TA_GRAMMAR_for_statement || symbol == TA_GRAMMAR_switch_body ||
        symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_class_expression ||
        symbol == TA_GRAMMAR_abstract_class_declaration;
}

/* At the end of the block or catch scope a frame opened, the slots of its let, const, class and
 * catch bindings go to the spare pool: no code after the scope reads them, and a closure that
 * captures one holds its cell, not its slot. 400 sibling blocks of one const each take one slot. */
static void ta_tree_release_scope(ta_tree_lowering *lowering, const ta_tree_frame *frame)
{
    const ta_resolved_source *resolved = lowering->resolved;
    const tinyparse_tree_cursor *node = (const tinyparse_tree_cursor *)&frame->node;
    uint32_t start = tinyparse_tree_cursor_start_byte(node), end = tinyparse_tree_cursor_end_byte(node), kept = 0;
    for (uint32_t i = 0; i < lowering->local_count; ++i) {
        ta_tree_local local = lowering->locals[i];
        const ta_resolved_binding *binding = local.binding < resolved->binding_count ? &resolved->bindings[local.binding] : NULL;
        const ta_resolved_scope *scope = binding ? &resolved->scopes[binding->scope] : NULL;
        bool lexical = binding && (binding->kind == TA_BIND_LET || binding->kind == TA_BIND_CONST ||
            binding->kind == TA_BIND_CLASS || binding->kind == TA_BIND_CATCH);
        /* A class's private names and own name: no code after its body names them, and its methods
         * hold their cells, not the slots. */
        bool own = scope != NULL && scope->kind == TA_SCOPE_CLASS;
        if (((!local.cell && lexical && (scope->kind == TA_SCOPE_BLOCK || scope->kind == TA_SCOPE_CATCH)) || own) &&
            scope->symbol == frame->symbol && scope->start >= start && scope->end <= end) {
            ta_tree_keep_slot(lowering, &lowering->spare, local.slot);
            continue;
        }
        lowering->locals[kept++] = local;
    }
    lowering->local_count = kept;
}

/* Leaves the frame on top: its case's leave, whose values replace its children's. */
static bool ta_tree_close(ta_tree_lowering *lowering)
{
    ta_tree_frame *frame = &(*ta_tree_frame_at(lowering, lowering->frame_count - 1));
    const ta_tree_case *entry = lowering->cases[frame->symbol];
    if (entry->leave == NULL) {
        if (ta_tree_block_scope(frame->symbol)) ta_tree_release_scope(lowering, frame);
        return true;
    }
    uint32_t children = lowering->value_count;
    if (!entry->leave(lowering, frame)) return ta_tree_refuse(lowering, &(*ta_tree_frame_at(lowering, lowering->frame_count - 1)).node);
    frame = &(*ta_tree_frame_at(lowering, lowering->frame_count - 1));
    uint32_t made = lowering->value_count - children;
    for (uint32_t i = 0; i < made; ++i) lowering->values[frame->values + i] = lowering->values[children + i];
    lowering->value_count = frame->values + made;
    if (lowering->completes && made == 1 && ta_tree_completion_reset(frame->symbol)) {
        ta_ir *ir = &lowering->ir;
        uint32_t statement = lowering->values[frame->values];
        uint32_t reset = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->completion, .variable = TA_DYNAMIC,
            .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})});
        lowering->values[frame->values] = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[statement].type,
            .body = {(uint32_t[]){reset, statement}, 2}});
    }
    if (ta_tree_block_scope(frame->symbol)) ta_tree_release_scope(lowering, frame);
    if (ta_tree_statement_scoped(lowering)) ta_tree_give_back(lowering, frame->taken);
    return true;
}

void ta_tree_give_back(ta_tree_lowering *lowering, uint32_t taken)
{
    for (uint32_t i = taken; i < lowering->taken_count; ++i) ta_tree_keep_slot(lowering, &lowering->spare, lowering->taken[i]);
    if (taken < lowering->taken_count) lowering->taken_count = taken;
}

bool ta_tree_lower(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *node)
{
    uint32_t base = lowering->frame_count;
    if (!ta_tree_open(lowering, node)) return false;
    while (lowering->frame_count > base) {
        ta_tree_frame *frame = &(*ta_tree_frame_at(lowering, lowering->frame_count - 1));
        if (!frame->leaving) {
            frame->leaving = true;
            tinyparse_tree_cursor_storage child = frame->node;
            tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&child;
            bool found = frame->visit == TA_TREE_CHILDREN ? tinyparse_tree_cursor_goto_first_child(cursor) != 0 :
                frame->visit == TA_TREE_FIELD ? ta_tree_child(lowering, (ta_grammar_field)frame->field, &child) :
                frame->visit == TA_TREE_SELF;
            if (found) {
                if (!ta_tree_open(lowering, &child)) return false;
                continue;
            }
        }
        if (!ta_tree_close(lowering)) return false;
        tinyparse_tree_cursor_storage next = (*ta_tree_frame_at(lowering, --lowering->frame_count)).node;
        if (lowering->frame_count == base) break;
        const ta_tree_frame *parent = &(*ta_tree_frame_at(lowering, lowering->frame_count - 1));
        if (parent->visit == TA_TREE_CHILDREN && tinyparse_tree_cursor_goto_next_sibling((tinyparse_tree_cursor *)&next) &&
            !ta_tree_open(lowering, &next)) return false;
    }
    return !lowering->ir.failed;
}

static void ta_tree_free(ta_tree_source *tree)
{
    if (tree->parser) tinyparse_parser_free(tree->parser);
    tree->parser = NULL;
}

void ta_tree_release(ta_tree_trees *trees)
{
    for (uint32_t i = 0; i < TA_TREE_KEPT; ++i) ta_tree_free(&trees->kept[i]);
    trees->current = NULL;
}

ta_tree_source *ta_tree_held(const ta_tree_unit *unit)
{
    return unit->compilation->trees->current;
}

/* An empty slot, else the least recently used one, freed. */
static uint32_t ta_tree_vacate(ta_tree_trees *trees)
{
    uint32_t slot = 0;
    for (uint32_t i = 1; i < TA_TREE_KEPT && trees->kept[slot].parser != NULL; ++i)
        if (trees->kept[i].parser == NULL || trees->used[i] < trees->used[slot]) slot = i;
    if (trees->current == &trees->kept[slot]) trees->current = NULL;
    ta_tree_free(&trees->kept[slot]);
    return slot;
}

void ta_tree_retain(ta_tree_trees *trees, ta_tree_source tree)
{
    uint32_t slot = ta_tree_vacate(trees);
    trees->kept[slot] = tree;
    trees->used[slot] = ++trees->clock;
}

/* Makes the source's tree the held one: a kept tree (its scan's, or one lowering parsed), else
 * parsed again. */
bool ta_tree_hold(const ta_tree_unit *unit, uint32_t source)
{
    ta_tree_trees *trees = unit->compilation->trees;
    ta_bytes text = unit->compilation->sources[source].text;
    for (uint32_t i = 0; i < TA_TREE_KEPT; ++i) {
        ta_tree_source *kept = &trees->kept[i];
        if (kept->parser == NULL || kept->source != source) continue;
        if (kept->text.data == text.data && kept->text.length == text.length) {
            trees->used[i] = ++trees->clock;
            trees->current = kept;
            return true;
        }
        if (trees->current == kept) trees->current = NULL;
        ta_tree_free(kept); /* parsed from a text the source no longer has */
    }
    ta_tree_vacate(trees); /* before the parse, which may need what it frees */
    ta_tree_parsed parsed = {.module = ta_source_module(unit->compilation, source)};
    tinyparse_parser *parser = ta_tree_parse(unit->scanner, &unit->compilation->sources[source], &parsed);
    /* The pool reuses its freed chunks without merging them, and kept trees hold some of it, so a parse
     * that once fit can run out: every kept tree is freed, and with no parser alive the engine starts
     * over. */
    if (parser == NULL && parsed.status == TA_TINYSCRIPT_LIMIT) {
        ta_tree_release(trees);
        if (ta_scanner_reset(unit->scanner)) parser = ta_tree_parse(unit->scanner, &unit->compilation->sources[source], &parsed);
    }
    if (parser == NULL) {
        /* It parsed once, in the scan: what fails now is a limit, which the diagnostic names. */
        parsed.diagnostic.source = source;
        ta_fail(unit->compilation, parsed.status, parsed.diagnostic);
        return false;
    }
    ta_tree_retain(trees, (ta_tree_source){parser, {tinyparse_parser_tree(parser), parsed.grammar}, source, text});
    return ta_tree_hold(unit, source);
}

/* The function that starts at offset, found from the root: true at a function declaration; false
 * with node at the outermost other node that starts there (an arrow function, a method, ...), or at
 * the root when none does. */
static bool ta_tree_find(const ta_syntax *syntax, uint32_t offset, tinyparse_tree_cursor_storage *node)
{
    tinyparse_tree_cursor_init(node, syntax->tree);
    tinyparse_tree_cursor_storage storage = *node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&storage;
    bool outermost = false;
    for (;;) {
        if (tinyparse_tree_cursor_start_byte(cursor) == offset) {
            ta_grammar_symbol symbol = ta_symbol(syntax, cursor);
            bool wrapper = symbol == TA_GRAMMAR_export_statement || symbol == TA_GRAMMAR_program;
            if (ta_tree_function_symbol(symbol)) {
                *node = storage;
                return true;
            }
            if (!outermost && !wrapper) {
                *node = storage;
                outermost = true;
            }
        }
        /* The child that holds offset; not the first that ends after it, since a comment the parser
         * attaches may come before the node it follows (async, a comment, function). */
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        while (tinyparse_tree_cursor_end_byte(cursor) <= offset || tinyparse_tree_cursor_start_byte(cursor) > offset)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return false;
    }
}

/* A proven incoming lane is an ABI fact, not a declared contract. Its mutable
 * binding may still widen to a boxed local without changing callers already lowered. */
static bool ta_tree_proven_parameter(const ta_function *function, uint32_t index)
{
    const ta_function_summary *summary = function->summary;
    if (!summary || !summary->closed || index >= function->parameter_count || index >= TA_MAX_PARAMETERS) return false;
    uint8_t type = summary->parameters[index];
    return type == TA_NUMBER || type == TA_BOOLEAN || type == TA_STRING;
}

/* Builds the function's tree: its parameters bound to their slots, its body, and what ends it. */
static uint32_t ta_tree_build(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *declaration)
{
    ta_function *function = lowering->body->function;
    const ta_resolved_source *resolved = lowering->resolved;
    ta_grammar_symbol symbol = ta_symbol(lowering->syntax, (const tinyparse_tree_cursor *)declaration);
    /* A class as the root is its default constructor, unless the root is a field's value, a class
     * expression the initializer evaluates. */
    const ta_lexical *member = lowering->body->lexical;
    if (member != NULL && member->auto_accessor) return ta_tree_auto_accessor(lowering, declaration);
    if ((symbol == TA_GRAMMAR_class_declaration || symbol == TA_GRAMMAR_abstract_class_declaration ||
         symbol == TA_GRAMMAR_class_expression) &&
        !(member != NULL && member->initializer && !member->static_block)) return ta_tree_default_constructor(lowering);
    lowering->function = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count, sizeof *resolved->functions},
                                         tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)declaration));
    if (lowering->function == TA_RESOLVE_NONE) return 0;
    /* Eval code's completion value: a local of its own, never a temporary another statement reuses. */
    lowering->completes = ta_tree_eval_code(lowering, false);
    if (lowering->completes) {
        if (function->parameter_count + function->local_count >= TA_MAX_LOCALS) return ta_tree_frame_full(lowering);
        lowering->completion = function->parameter_count + function->local_count;
        if (!ta_append_local_type(lowering->program->scratch, function, TA_DYNAMIC)) return ta_tree_frame_full(lowering);
    }
    /* The parameters: the function scope's parameter bindings, by name, in the frame's first slots;
     * a generic entry's (ta_build_dispatch) after its receiver, each a tagged value. */
    const ta_function *source = lowering->body->generic_source ? lowering->body->generic_source : function;
    uint32_t base = lowering->body->generic_source ? 1 : 0;
    bool parameter_forms = false;
    uint32_t source_parameters = ta_function_source_parameters(source);
    for (uint32_t index = 0; index < source_parameters; ++index)
        parameter_forms = parameter_forms || ta_tree_parameter_form(source, index);
    /* An exported async function called by its name gets its promise from the generic entry. */
    if (((source->names_arguments && !source->generator) || (source->async && function->exported)) && !base) {
        /* The generic entry's result, which alone has the lanes an arguments object needs. */
        if (!source->result_contract || source->async) function->result_type = TA_DYNAMIC;
        return ta_tree_dispatch_entry(lowering);
    }
    if (source->generator && !base && !function->exported) {
        /* Only the embedder calls a generator's body by its own name, and only an exported one;
         * every guest call takes the generic entry (lower-tree-function.c). */
        ta_ir *ir = &lowering->ir;
        ir->result = function->result_type;
        ir->result_shape = function->result_shape;
        uint32_t never = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
        return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {&never, 1}});
    }
    uint32_t scope = resolved->functions[lowering->function].scope;
    /* A field's initializer (not a static block's) returns its value. Its value node may be a
     * function of its own (an arrow, a function expression), which resolve records at the same
     * start: that function's parameters are its own, and the initializer creates its closure. */
    const ta_lexical *lexical = lowering->body->lexical;
    bool initializer = lexical != NULL && lexical->initializer && !lexical->static_block;
    uint32_t copied = 0; /* The copies of annotated parameters whose bindings are tagged locals. */
    for (uint32_t binding = initializer ? TA_RESOLVE_NONE : resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE;
         binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->kind != TA_BIND_PARAMETER) continue;
        /* A name a pattern, a default or a rest binds is the prologue's (lower-tree-function.c); a
         * captured one is made a cell there. */
        if (entry->pattern) continue;
        /* A main the embedder calls with its command line binds no value: args is the host's
         * arguments, read only as log_arguments reads them (ta_tree_arguments_log). */
        if (source->arguments_main) continue;
        uint32_t index = 0;
        while (index < source_parameters && !ta_equal(source->parameters[index], entry->name)) ++index;
        if (index == source_parameters) return 0;
        if (ta_tree_parameter_form(source, index)) continue;
        /* A generic entry still receives tagged lanes. Check the annotation before its body or
         * any capture can observe the parameter, without changing the call's representation. */
        uint8_t incoming = base ? TA_DYNAMIC : ta_function_source_type(function, index);
        if (!parameter_forms && entry->scalar_contract != 0 && incoming == TA_DYNAMIC) {
            ta_ir *ir = &lowering->ir;
            uint32_t value = ta_tree_assert_binding(lowering, binding,
                ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = index + base, .type = incoming}));
            if (value == 0) return 0;
            /* A required number or boolean carries the checked value in a local of its type, as the
             * typed entry's parameter: its reads take typed arithmetic, its writes assert the same
             * contract. The lane keeps the tagged value the check accepted. */
            uint8_t want = entry->scalar_contract;
            uint32_t carried = !entry->scalar_optional && (want == TA_NUMBER || want == TA_BOOLEAN) &&
                !ta_tree_widened(lowering, binding) && !entry->redeclared ? ta_tree_slot(lowering, want) : UINT32_MAX;
            if (carried != UINT32_MAX) {
                if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = carried, .type = want})) return 0;
                uint32_t carry = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = carried, .variable = want, .value = value});
                uint32_t steps[2] = {copied, carry};
                copied = copied == 0 ? carry : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, 2}});
                continue;
            }
            uint32_t check = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = index + base, .variable = incoming,
                .value = ta_ir_box(ir, value, entry->start + 1)});
            uint32_t steps[2] = {copied, check};
            copied = copied == 0 ? check : ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, 2}});
        }
        /* A generic entry's parameters are tagged already; a speculative lane may widen.
         * An annotated or source-proven lane keeps the representation callers pass:
         * only its binding moves to a tagged local, filled from the incoming lane. */
        if (!base && function->specialization == NULL && ta_tree_widened(lowering, binding) && !entry->captured &&
            ta_function_source_type(function, index) != TA_DYNAMIC &&
            (!(function->inferred_parameters & (1u << index)) || ta_tree_proven_parameter(function, index))) {
            uint8_t type = ta_function_source_type(function, index);
            uint32_t slot = ta_tree_declare_binding(lowering, binding, TA_DYNAMIC);
            if (slot == UINT32_MAX) return 0;
            uint32_t copy = ta_ir_local_set(&lowering->ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC,
                .value = ta_ir_box(&lowering->ir, ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = index, .type = type}), 0)});
            uint32_t steps[2] = {copied, copy};
            copied = copied == 0 ? copy : ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {steps, 2}});
            continue;
        }
        if (!base && function->specialization == NULL && ta_tree_widened(lowering, binding)) function->parameter_types[index] = TA_DYNAMIC;
        if (!ta_tree_add_entry(lowering, (ta_tree_local){.binding = binding, .slot = index + base,
            .type = base ? TA_DYNAMIC : ta_function_source_type(function, index)})) return 0;
    }
    /* An arrow's body is its arrow_body child's (a node of no field): a block, or an expression
     * whose value it returns. */
    tinyparse_tree_cursor_storage body = *declaration;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&body;
    bool arrow = !initializer && ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_arrow_function, expression = initializer;
    if (arrow) {
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return 0;
        while (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_arrow_body)
            if (!tinyparse_tree_cursor_goto_next_sibling(cursor)) return 0;
    } else if (initializer) {
        /* A field's initializer: its value, returned (lower-tree-class.c). */
    } else if (!ta_goto_field(lowering->syntax, cursor, TA_GRAMMAR_FIELD_body)) return 0;
    if (arrow) {
        if (!ta_goto_field(lowering->syntax, (tinyparse_tree_cursor *)&body, TA_GRAMMAR_FIELD_body)) return 0;
        expression = ta_symbol(lowering->syntax, (tinyparse_tree_cursor *)&body) != TA_GRAMMAR_statement_block;
    }
    /* What runs before the body's statements (lower-tree-function.c): its captures, cells and
     * hoisted functions. */
    uint32_t prologue = 0;
    if (!ta_tree_prologue(lowering, &body, &prologue) || !ta_tree_lower(lowering, &body) || lowering->value_count != 1) return 0;
    uint32_t statements = lowering->values[0];
    ta_ir *ir = &lowering->ir;
    uint8_t body_type = expression ? ir->nodes[statements].type : TA_VOID;
    /* An arrow whose body is a call of a function that returns nothing, (r) => record(r), runs it
     * for its effects and gives undefined (15.3.5): its body is a statement, and the return of
     * undefined below ends it, as a block that runs off its end does. */
    if (expression && (body_type == TA_VOID || body_type == TA_IR_NEVER)) expression = false;
    if (expression) {
        /* A concise body's result obeys the same contract as a return statement. */
        const ta_function *annotated = lowering->body->generic_source ? lowering->body->generic_source : function;
        if (annotated->result_contract || annotated->result_optional) {
            statements = ta_tree_assert_result(lowering, statements);
            if (statements == 0) return 0;
        } else if (function->infer_result) lowering->returns = lowering->returns == 0 || lowering->returns == body_type ? body_type : TA_DYNAMIC;
        else if (body_type == TA_DYNAMIC && function->result_type != TA_DYNAMIC) {
            (void)ta_tree_widen_result(lowering);
            return 0;
        } else if (body_type != function->result_type && function->result_type != TA_DYNAMIC) return 0;
        /* An async arrow's value completes its generator (its promise), as a return's does. */
        uint32_t value = ta_ir_return(ir, (ta_ir_return_fields){.site = ta_tree_site(lowering, &body),
            .value = ta_tree_generator_result(lowering, statements)});
        statements = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_VOID, .body = {&value, 1}});
    }
    if (lowering->derived_exit != 0) {
        /* A derived constructor whose returns in a catching try leave its body (ta_tree_derived_return):
         * the body in the block they leave, then the one return of what they kept, undefined when the
         * body ran off its end, whose check ta_tree_class_returns makes outside every try. */
        uint32_t kept = lowering->derived_kept - 1;
        ta_ir_attach(ir, lowering->derived_exit, statements);
        uint32_t steps[3] = {
            ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = kept, .variable = TA_DYNAMIC,
                .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})}),
            lowering->derived_exit,
            ta_ir_return(ir, (ta_ir_return_fields){.value = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = kept, .type = TA_DYNAMIC})})};
        statements = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER, .body = {steps, 3}});
    }
    /* The result: an annotation's, or what the returns gave (d-summaries: a callee compiled before
     * its callers settles it). A body that can end without a return gives undefined. */
    bool ends = ir->nodes[ir->nodes[statements].last].kind == TA_IR_RETURN || ir->nodes[statements].type == TA_IR_NEVER;
    if (lowering->completes) { /* Eval code returns its completion value, a tagged one; it has no return of its own. */
        ends = ir->nodes[statements].type == TA_IR_NEVER;
        lowering->returns = TA_DYNAMIC;
    }
    if (function->infer_result) {
        uint8_t type = lowering->returns ? lowering->returns : TA_VOID;
        if (!ends && type != TA_VOID) type = TA_DYNAMIC;
        if (type == TA_NULL) type = TA_DYNAMIC;
        function->result_type = type;
    } else if (!ends && !ta_tree_result_contract(lowering) && function->result_type != TA_VOID && function->result_type != TA_DYNAMIC) {
        (void)ta_tree_widen_result(lowering);
        return 0;
    }
    ir->result = function->result_type;
    ir->result_shape = function->result_shape;
    uint32_t root = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_IR_NEVER});
    if (copied != 0) ta_ir_attach(ir, root, copied);
    ta_ir_attach(ir, root, prologue);
    if (lowering->completes)
        ta_ir_attach(ir, root, ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = lowering->completion, .variable = TA_DYNAMIC,
            .value = ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC})}));
    ta_ir_attach(ir, root, statements);
    if (function->result_type == TA_VOID) {
        ir->nodes[root].type = TA_VOID;
        return root;
    }
    if (!ends) {
        uint32_t undefined = lowering->completes ? ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = lowering->completion, .type = TA_DYNAMIC}) :
            ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
        if (ta_tree_result_contract(lowering)) {
            undefined = ta_tree_assert_scalar(lowering, undefined, ta_tree_result_contract(lowering));
            if (undefined == 0) return 0;
        }
        ta_ir_attach(ir, root, ta_ir_return(ir, (ta_ir_return_fields){.value = ta_tree_generator_result(lowering, undefined)}));
    }
    /* After a body's last return, as every body ends: the call inliner reads it. */
    ta_ir_attach(ir, root, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}));
    return ta_tree_class_returns(lowering) ? root : 0;
}

bool ta_tree_exhausted(ta_place *reader, const ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *whole)
{
    ta_compilation *compilation = reader->compilation;
    compilation->status = TA_TINYSCRIPT_OK;
    *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
    const tinyparse_tree_cursor_storage *at = lowering->has_refused ? &lowering->refused : whole;
    reader->offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)at);
    return ta_limit(reader, "compilation workspace exhausted");
}

bool ta_tree_bug_at(const ta_tree_bug *error, const tinyparse_tree_cursor_storage *node)
{
    const tinyparse_tree_cursor *cursor = (const tinyparse_tree_cursor *)node;
    ta_place *reader = error->place;
    if (error->function && error->function->frame_full) { /* A local refused past the frame, by a path with no lowering to say so. */
        reader->offset = tinyparse_tree_cursor_start_byte(cursor);
        return ta_limit(reader, TA_TREE_FRAME_FULL);
    }
    ta_bytes what = error->what ? ta_text(error->what) : (ta_bytes){0};
    if (!error->what) {
        tinyparse_string name = tinyparse_tree_symbol_name(error->syntax->tree, tinyparse_tree_cursor_kind(cursor));
        what = (ta_bytes){name.pointer, name.length};
    }
    ta_bytes prefix = ta_text("internal lowering error: ");
    char *message = ta_allocate(&reader->compilation->arena, prefix.length + what.length + 1, 1);
    if (message == NULL) return ta_error(reader, "internal lowering error");
    ta_copy(message, prefix.data, prefix.length);
    if (what.length) ta_copy(message + prefix.length, what.data, what.length);
    message[prefix.length + what.length] = 0;
    reader->offset = tinyparse_tree_cursor_start_byte(cursor);
    return ta_error(reader, message);
}

/* One lowering of the function from its tree into its code: true when its code is written. */
/* The intrinsics a kernel may call: none runs guest code or asks the host, so nothing between its
 * guard and its end can replace a Math method (d-patched-builtins). */
static bool ta_tree_kernel_intrinsic(uint32_t intrinsic)
{
    static const uint16_t kernel[] = {
        TA_INTRINSIC_NUMBER_INT32, TA_INTRINSIC_NUMBER_REMAINDER, TA_INTRINSIC_NUMBER_POWER, TA_INTRINSIC_VALUE_NUMBER,
        TA_INTRINSIC_STRING_TO_NUMBER, TA_INTRINSIC_BIGINT_TO_NUMBER, TA_INTRINSIC_MAP_NEW, TA_INTRINSIC_MAP_GET,
        TA_INTRINSIC_MAP_SET, TA_INTRINSIC_MAP_HAS, TA_INTRINSIC_MAP_DELETE, TA_INTRINSIC_MAP_CLEAR, TA_INTRINSIC_MAP_SIZE,
        TA_INTRINSIC_SET_NEW, TA_INTRINSIC_SET_ADD_VALUE, TA_INTRINSIC_SET_HAS_VALUE, TA_INTRINSIC_SET_DELETE_VALUE,
        TA_INTRINSIC_SET_CLEAR, TA_INTRINSIC_SET_SIZE,
    };
    for (size_t row = 0; row < sizeof kernel / sizeof kernel[0]; ++row)
        if (kernel[row] == intrinsic) return true;
    return false;
}

bool ta_tree_kernel(const ta_ir *ir)
{
    for (uint32_t node = 0; node < ir->count; ++node) {
        uint8_t kind = ir->nodes[node].kind;
        if (kind == TA_IR_CALL_DEFINITION || kind == TA_IR_CALL_INDIRECT ||
            (kind == TA_IR_CALL_INTRINSIC && !ta_tree_kernel_intrinsic(ir->nodes[node].index))) return false;
    }
    return true;
}

/* What ta_tree_math_guard takes: the lowering as it was before the first body, and that body. */
typedef struct {
    const ta_tree_lowering *start;
    const tinyparse_tree_cursor_storage *declaration;
    uint32_t fast;
} ta_tree_math_bodies;

/* A body that calls Math methods by their operations (lower-tree-expression.c, ta_tree_math_enter)
 * runs only while each is still the original: math_original, asked once on entering, before the
 * body; otherwise the same function lowered again, reading them as properties. Only a kernel, a
 * body that calls no function and no intrinsic that may run guest code, is guarded so: nothing in
 * it can replace a method once the guard has passed. Any other body is lowered again with Math
 * generic throughout (widening->generic_math). Returns the function's root, or 0 to lower again. */
static uint32_t ta_tree_math_guard(ta_tree_lowering *lowering, ta_tree_math_bodies bodies)
{
    ta_ir *ir = &lowering->ir;
    ta_tree_widening *widening = lowering->widening;
    if (lowering->generic == NULL || !ta_tree_kernel(ir)) {
        widening->generic_math = true;
        widening->asked = true;
        return 0;
    }
    uint32_t names[TA_TREE_MATH_NAMES], count = lowering->math_name_count;
    bool number = lowering->math_number;
    for (uint32_t index = 0; index < count; ++index) names[index] = lowering->math_names[index];
    ta_ir kept = *ir;
    *lowering = *bodies.start;
    lowering->ir = kept;
    lowering->widening = lowering->generic;
    lowering->math_generic = true;
    uint32_t generic = ta_tree_build(lowering, bodies.declaration);
    lowering->widening = widening;
    if (generic == 0) {
        /* A widening the second body asked is taken in the next lowering of both. */
        if (!lowering->generic->asked) widening->generic_math = true;
        widening->asked = true;
        return 0;
    }
    ir = &lowering->ir;
    uint32_t guard = 0;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t name = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)names[index], .type = TA_STRING});
        uint32_t original = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_MATH_ORIGINAL,
            .type = TA_BOOLEAN, .arguments = {&name, 1}});
        guard = guard == 0 ? original :
            ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN, .left = guard, .right = original});
    }
    if (number) { /* The global Number is still the realm's own (d-patched-builtins). */
        uint32_t which = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = TA_NATIVE_GLOBAL_NUMBER, .type = TA_BOOLEAN});
        uint32_t original = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CONSTRUCTOR_ORIGINAL,
            .type = TA_BOOLEAN, .arguments = {&which, 1}});
        guard = guard == 0 ? original :
            ta_ir_binary(ir, (ta_ir_binary_fields){.opcode = TA_IR_OP_I32_AND, .type = TA_BOOLEAN, .left = guard, .right = original});
    }
    uint32_t then = ta_ir_then(ir, (ta_ir_then_fields){.body = {&bodies.fast, 1}});
    uint32_t body[2] = {ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = guard, .consequent = then}), generic};
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = ir->nodes[generic].type, .body = {body, 2}});
}


static bool ta_tree_attempt(ta_tree_lowering *lowering, const tinyparse_tree_cursor_storage *declaration)
{
    ta_body *body = lowering->body;
    ta_arena *arena = body->program->scratch;
    ta_reserve_literals(body->program, tinyparse_tree_cursor_end_byte((const tinyparse_tree_cursor *)declaration) -
        tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)declaration));
    size_t top = arena->capacity;
    /* Not cleared: each stack and table writes an entry before it reads it, below its count. */
    uint8_t *stacks = ta_take_top(arena, TA_TREE_FRAME_BYTES + TA_TREE_TABLE_BYTES + TA_TREE_VALUES * sizeof(uint32_t));
    if (stacks == NULL) return lowering->ir.exhausted = true, lowering->outcome = TA_TREE_OUTCOME_LIMIT, false;
    size_t bottom = arena->capacity;
    ta_tree_frames(lowering, stacks);
    ta_tree_tables(lowering, stacks + TA_TREE_FRAME_BYTES);
    lowering->values = (uint32_t *)(stacks + TA_TREE_FRAME_BYTES + TA_TREE_TABLE_BYTES);
    ta_ir_begin(&lowering->ir, arena);
    lowering->ir.program = body->program;
    lowering->ir.result_shape = body->function->result_shape;
    const ta_place *saved = body->place;
    body->place = lowering->place;
    lowering->math_generic = lowering->generic == NULL || lowering->widening->generic_math;
    const ta_tree_lowering start = *lowering;
    uint32_t root = ta_tree_build(lowering, declaration);
    if (root != 0 && (lowering->math_name_count != 0 || lowering->math_number))
        root = ta_tree_math_guard(lowering, (ta_tree_math_bodies){&start, declaration, root});
    if (root != 0 && body->function->specialization == NULL) ta_tree_inline_keep(lowering, root);
    lowering->ir.function = body->function;
    bool written = ta_ir_prepare(&lowering->ir, &root, true);
    written = written && lowering->compilation->status == TA_TINYSCRIPT_OK && ta_ir_emit_code(&lowering->ir, body, root);
    if (written) written = ta_body_finish(body);
    written = ta_body_written(body) && written && lowering->compilation->status == TA_TINYSCRIPT_OK;
    if (!written) body->function->inline_body = NULL;
    body->place = saved;
    ta_ir_end(&lowering->ir);
    /* The stacks went first at the top; given back when nothing but the walk's values took it since. */
    if (arena->capacity == bottom || arena->capacity == lowering->grown_low) arena->capacity = top;
    return written;
}

bool ta_tree_function(const ta_tree_unit *unit, ta_place *reader, ta_body *body)
{
    ta_function *function = body->function;
    /* A generic entry (ta_build_dispatch) compiles its source's body; a nested function's carries
     * its captures (body->lexical). */
    const ta_function *source = body->generic_source ? body->generic_source : function;
    const ta_lexical *lexical = body->lexical;
    if (source->evaluator) return ta_tree_evaluator(unit, reader, body);
    /* A module that does not link is never evaluated, and nothing outside its import()s reaches it: its
     * functions trap in the selected backend. */
    if (source->source < body->program->source_capacity && body->program->plans[source->source].link_error) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, body, function->result_type);
        if (!ta_start_write(&tree, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}))) return false;
        if (!ta_body_finish(body)) return false;
        return ta_body_written(body);
    }
    /* A Script's entry is its top level, lowered as a module's is (lower-tree-module.c). Its generic
     * entry is only the code slot of a direct eval's environment closure there, never called. */
    if (source->script && !body->generic_source) return ta_tree_script(unit, reader, body);
    if (source->script && !source->evaluator) {
        ta_start_tree tree;
        ta_ir *ir = ta_start_begin(&tree, body, function->result_type);
        if (!ta_start_write(&tree, ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0}))) return false;
        if (!ta_body_finish(body)) return false;
        return ta_body_written(body);
    }
    const ta_source_facts *facts = reader->source;
    if (facts->tree_facts == NULL || !ta_tree_hold(unit, source->source))
        return reader->compilation->status != TA_TINYSCRIPT_OK ? false : ta_error(reader, "internal lowering error: syntax tree unavailable");
    ta_tree_source *held = ta_tree_held(unit);
    ta_tree_bug error = {reader, &held->syntax, NULL, function};
    tinyparse_tree_cursor_storage declaration;
    uint8_t member = ta_tree_class_member(&(ta_tree_class_unit){&held->syntax, reader, lexical}, &declaration);
    if (!member && !ta_tree_find(&held->syntax, source->text_start, &declaration)) return ta_tree_bug_at(&error, &declaration);
    error.what = source->script ? "script function used as a value" :
        function->local_count != 0 ? "function with locals before its body" :
        lexical && !member && (lexical->method || lexical->home) ? "method" :
        lexical && !member && (lexical->fields || lexical->initializer || lexical->static_block) ? "class field or static block" :
        lexical && !member && lexical->implicit_derived ? "derived class constructor" :
        body->generic_source && !member && source->callable_kind >= TA_JS_CLASS ? "class used as a value" :
        body->generic_source && body->library && !body->program->builtins ? "library function used as a value" : NULL;
    if (error.what) return ta_tree_bug_at(&error, &declaration);
    const ta_tree_case *cases[TA_GRAMMAR_SYMBOL_COUNT];
    ta_tree_case_table(cases);
    tinyparse_tree_cursor_storage uncovered = declaration;
    /* An auto-accessor's getter or setter lowers nothing of its field: the compiler makes its body. */
    if (member != TA_TREE_MEMBER_AUTO_ACCESSOR && !ta_tree_covers(&facts->tree_facts->resolved, cases) &&
        !ta_tree_covered(&held->syntax, cases, &uncovered))
        return ta_tree_bug_at(&error, &uncovered);
    ta_compilation *compilation = unit->compilation;
    ta_emission_mark mark = ta_mark_emission(body);
    uint8_t result = function->result_type;
    ta_tree_widening widening = {0}, generic = {0};
    ta_tree_lowering lowering;
    const ta_place entered = *reader;
    uint32_t self_tries = 0;
    bool tried_dynamic = false;
    for (bool widened_all = false;;) {
        *reader = entered;
        lowering = (ta_tree_lowering){.compilation = compilation, .program = body->program, .body = body, .place = reader,
            .syntax = &held->syntax, .resolved = &facts->tree_facts->resolved, .text = {compilation->sources[source->source].text.data,
            compilation->sources[source->source].text.length}, .cases = cases,
            .value_capacity = TA_TREE_VALUES, .widening = &widening, .generic = &generic};
        widening.asked = false;
        widening.self_called = false;
        generic.asked = false;
        if (ta_tree_attempt(&lowering, &declaration)) {
            if (body->program->value_uses_full) {
                compilation->status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            /* Direct recursion settles at a fixed point, optimistically: when the calls of itself
             * dispatched, it is lowered again with them direct, taken to give a scalar (the result
             * inferred, else a number). The assumption is kept when the lowering infers that result
             * again: every return then gives it whenever the calls of itself do. Otherwise the result
             * it inferred is tried once more, and then the calls dispatch as at first. */
            uint8_t inferred = function->result_type;
            bool scalar = inferred == TA_NUMBER || inferred == TA_STRING || inferred == TA_BOOLEAN;
            if (widening.self_result != 0 ? inferred == widening.self_result : !widening.self_called || self_tries != 0)
                return true;
            ++self_tries;
            widening.self_result = widening.self_result == 0 ? (scalar ? inferred : TA_NUMBER) :
                scalar && self_tries < 3 ? inferred : 0;
            ta_restore_emission(body, &mark);
            function->result_type = widening.result || generic.result ? TA_DYNAMIC : result;
            function->local_count = 0;
            continue;
        }
        if (compilation->status != TA_TINYSCRIPT_OK && compilation->status != TA_TINYSCRIPT_UNSUPPORTED) return false;
        ta_restore_emission(body, &mark);
        if (body->program->value_uses_full) {
            compilation->status = TA_TINYSCRIPT_LIMIT;
            return false;
        }
        ta_tree_outcome outcome = ta_tree_classify_failure(&lowering);
        if (outcome == TA_TREE_OUTCOME_LIMIT) {
            if (lowering.ir.exhausted) return ta_tree_exhausted(reader, &lowering, &declaration);
            if (body->program->output_full) { /* The code ran out of room: a LIMIT too, which compiler.c names. */
                compilation->status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            if (lowering.early) {
                compilation->status = TA_TINYSCRIPT_OK;
                reader->offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&lowering.refused);
                return ta_tree_report(reader, &lowering);
            }
            return ta_tree_bug_at(&error, lowering.has_refused ? &lowering.refused : &declaration);
        }
        if (outcome == TA_TREE_OUTCOME_EARLY || outcome == TA_TREE_OUTCOME_UNSUPPORTED) {
            /* An early error, or a refusal with its reason, stands whatever the types. */
            compilation->status = TA_TINYSCRIPT_OK;
            reader->offset = tinyparse_tree_cursor_start_byte((const tinyparse_tree_cursor *)&lowering.refused);
            return ta_tree_report(reader, &lowering);
        }
        function->result_type = widening.result || generic.result ? TA_DYNAMIC : result;
        function->local_count = 0;
        compilation->status = TA_TINYSCRIPT_OK;
        *compilation->diagnostic = (ta_tinyscript_diagnostic){0};
        if (outcome == TA_TREE_OUTCOME_WIDEN) continue;
        /* An unannotated parameter is tried as a number first; then as any value (d-summaries). */
        if (!widened_all && function->inferred_parameters) {
            for (uint32_t j = 0; j < function->parameter_count; ++j)
                if ((function->inferred_parameters & (1u << j)) && !ta_tree_proven_parameter(function, j))
                    function->parameter_types[j] = TA_DYNAMIC;
            widened_all = true;
            continue;
        }
        /* A refusal under an assumed result of the function's own calls is tried without it. */
        if (widening.self_result != 0) {
            widening.self_result = 0;
            continue;
        }
        /* Last-resort fallback: lower once completely dynamically (all bindings and result tagged,
         * generic Math, no optimistic self-recursion). Runs only after specialization failed. */
        if (!tried_dynamic) {
            tried_dynamic = true;
            widening.all = true;
            widening.result = ta_tree_result_contract(&lowering) == 0;
            widening.generic_math = true;
            widening.self_result = 0;
            generic.all = true;
            generic.result = ta_tree_result_contract(&lowering) == 0;
            generic.generic_math = true;
            for (uint32_t j = 0; j < function->parameter_count; ++j)
                if ((function->inferred_parameters & (1u << j)) && !ta_tree_proven_parameter(function, j))
                    function->parameter_types[j] = TA_DYNAMIC;
            function->result_type = ta_tree_result_contract(&lowering) ? result : TA_DYNAMIC;
            continue;
        }
        break;
    }
    return ta_tree_bug_at(&error, lowering.has_refused ? &lowering.refused : &declaration);
}
