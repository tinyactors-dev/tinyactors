/* Known nonescaping callbacks across non-inlined helpers: a call edge that passes an inline
 * callback for a formal the helper only ever calls directly gets a private helper variant and a
 * private callback entry variant. The caller evaluates the callback's capture cells where the
 * argument stands and passes their handles after the helper's own parameters; the helper variant
 * passes them on to the callback entry, whose prologue binds the captures to those hidden slots.
 * No closure object or generic dispatch is made, and mutable cells stay the same cells. */
#include "lower-tree.h"

/* One call's argument expressions, in source order, up to the language's parameter limit. */
typedef struct {
    uint32_t starts[TA_SOURCE_PARAMETERS];
    uint32_t ends[TA_SOURCE_PARAMETERS];
    uint16_t symbols[TA_SOURCE_PARAMETERS];
    uint32_t total;
    bool spread;
} ta_callback_arguments;

typedef struct {
    const ta_resolved_source *resolved;
    uint32_t caller_function;
    uint32_t start, end;
} ta_callback_region;

typedef struct {
    ta_callback_capture entries[TA_SOURCE_PARAMETERS];
    uint8_t count;
} ta_callback_capture_list;

typedef struct {
    const ta_tree_unit *unit;
    ta_program *program;
    const ta_resolved_source *resolved;
    uint32_t source, caller_function;
    uint32_t argument_start, argument_end;
    uint16_t argument_symbol;
    uint8_t parameter;
    uint32_t formal_binding;
} ta_callback_candidate_request;

typedef struct {
    ta_callback_specialization specialization;
    ta_callback_capture_list captures;
} ta_callback_candidate;

typedef struct {
    uint32_t slot;
    uint8_t want;
} ta_callback_handle_request;

static bool ta_callback_field(const ta_syntax_node *node, ta_grammar_field field, ta_syntax_node *out)
{
    ta_syntax_node child = *node;
    if (!ta_node_field(&child, field)) return false;
    while (ta_trivia_symbol(ta_node_symbol(&child)))
        if (!ta_node_next(&child)) return false;
    *out = child;
    return true;
}

/* The direct call expression whose bare callee identifier starts at offset, or false. */
static bool ta_callback_call_node_at(const ta_syntax *syntax, uint32_t offset, ta_syntax_node *out)
{
    ta_syntax_node at = {syntax, {0}};
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&at.storage;
    tinyparse_tree_cursor_init(&at.storage, syntax->tree);
    for (;;) {
        if (ta_node_symbol(&at) == TA_GRAMMAR_member_or_call) {
            ta_syntax_node head = at;
            if (ta_callback_field(&at, TA_GRAMMAR_FIELD_head, &head) && ta_node_symbol(&head) == TA_GRAMMAR_identifier &&
                ta_node_start(&head) == offset) {
                *out = at;
                return true;
            }
        }
        if (!tinyparse_tree_cursor_goto_first_child(cursor)) return false;
        ta_syntax_node holder = at;
        bool held = false;
        do {
            if (ta_node_start(&at) > offset) break;
            if (ta_node_end(&at) > offset) {
                holder = at;
                held = true;
                break;
            }
        } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
        if (!held) return false;
        at = holder;
    }
}

static bool ta_callback_argument_symbol(ta_grammar_symbol symbol)
{
    return symbol != TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS && symbol != TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS &&
        symbol != TA_GRAMMAR_TOKEN_COMMA && !ta_trivia_symbol(symbol);
}

/* The argument expressions of a direct call, up to TA_SOURCE_PARAMETERS; spread and wider calls
 * are marked so the proof refuses them rather than truncating. */
static bool ta_callback_call_arguments(const ta_syntax_node *call, ta_callback_arguments *out)
{
    *out = (ta_callback_arguments){0};
    ta_syntax_node child = *call;
    if (!ta_node_first(&child)) return false;
    ta_syntax_node tail = child;
    while (ta_node_symbol(&tail) != TA_GRAMMAR_call_tail)
        if (!ta_node_next(&tail)) return false;
    ta_syntax_node arguments = tail;
    if (!ta_node_first(&arguments)) return false;
    while (ta_node_symbol(&arguments) != TA_GRAMMAR_arguments)
        if (!ta_node_next(&arguments)) return false;
    ta_syntax_node item = arguments;
    if (!ta_node_first(&item)) return true;
    do {
        ta_grammar_symbol symbol = ta_node_symbol(&item);
        if (!ta_callback_argument_symbol(symbol)) continue;
        if (symbol == TA_GRAMMAR_spread_element) {
            out->spread = true;
            return true;
        }
        uint32_t index = out->total++;
        if (index < TA_SOURCE_PARAMETERS) {
            out->starts[index] = ta_node_start(&item);
            out->ends[index] = ta_node_end(&item);
            out->symbols[index] = (uint16_t)symbol;
        }
    } while (ta_node_next(&item));
    return true;
}

static uint32_t ta_callback_resolved_function(const ta_resolved_source *resolved, uint32_t start, uint16_t symbol)
{
    uint32_t index = ta_resolve_find((ta_resolve_table){resolved->functions, resolved->function_count,
        sizeof *resolved->functions}, start);
    for (; index != TA_RESOLVE_NONE && index < resolved->function_count && resolved->functions[index].start == start; ++index)
        if (resolved->functions[index].symbol == symbol) return index;
    return TA_RESOLVE_NONE;
}

/* Whether every reference to the formal is a plain direct call of a helper's own body. */
bool ta_callback_target_analyze(const ta_callback_target_request *request)
{
    const ta_tree_unit *unit = request->unit;
    ta_program *program = request->program;
    uint32_t target = request->target;
    ta_callback_target *out = request->out;
    out->state = 2;
    out->count = 0;
    if (target >= program->definitions) return true;
    const ta_function *callee = &program->functions[target];
    if (callee->specialization != NULL || callee->rebound || callee->closure_entry || callee->script || callee->wrapper ||
        callee->generator || callee->async || callee->async_generator || callee->names_arguments || callee->evaluator ||
        callee->arguments_main || callee->parameter_count == 0 || callee->parameter_count > TA_SOURCE_PARAMETERS ||
        callee->inferred_parameters != 0 || !ta_plain_parameters(callee) || callee->text_end <= callee->text_start ||
        callee->source >= unit->compilation->source_count ||
        program->sources[callee->source] == NULL || program->sources[callee->source]->tree_facts == NULL) return true;
    const ta_resolved_source *resolved = &program->sources[callee->source]->tree_facts->resolved;
    uint32_t own = ta_resolve_function_of(resolved, callee->text_start, callee->text_end);
    if (own == TA_RESOLVE_NONE || resolved->functions[own].form != TA_FORM_DECLARATION || resolved->functions[own].sees_eval)
        return true;
    if (!ta_tree_hold(unit, callee->source))
        return unit->compilation->status == TA_TINYSCRIPT_OK;
    const ta_syntax *syntax = &ta_tree_held(unit)->syntax;
    uint32_t bindings[TA_SOURCE_PARAMETERS], scope = resolved->functions[own].scope;
    bool usable[TA_SOURCE_PARAMETERS], seen[TA_SOURCE_PARAMETERS];
    for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
        bindings[parameter] = TA_RESOLVE_NONE;
        usable[parameter] = false;
        seen[parameter] = false;
    }
    for (uint32_t binding = resolved->scopes[scope].first_binding; binding != TA_RESOLVE_NONE;
         binding = resolved->bindings[binding].next) {
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->kind != TA_BIND_PARAMETER) continue;
        for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
            if (callee->parameters[parameter].length == 0 || !ta_equal(entry->name, callee->parameters[parameter])) continue;
            bindings[parameter] = binding;
        }
    }
    for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
        uint32_t binding = bindings[parameter];
        if (binding == TA_RESOLVE_NONE || callee->parameter_types[parameter] != TA_DYNAMIC) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        if (entry->captured || entry->assigned || entry->redeclared || entry->pattern || entry->for_head ||
            entry->scalar_contract != 0 || entry->element_contract != 0 ||
            ta_resolve_canonical_binding(resolved, binding) != binding) continue;
        usable[parameter] = true;
    }
    for (uint32_t index = ta_tree_first_reference(resolved, callee->text_start);
         index < resolved->reference_count && resolved->references[index].start < callee->text_end; ++index) {
        const ta_resolved_reference *reference = &resolved->references[index];
        if (reference->binding == TA_RESOLVE_NONE) continue;
        uint32_t parameter = callee->parameter_count;
        for (uint32_t at = 0; at < callee->parameter_count; ++at)
            if (bindings[at] == reference->binding) parameter = at;
        if (parameter == callee->parameter_count || !usable[parameter]) continue;
        if (reference->function != own) {
            usable[parameter] = false;
            continue;
        }
        seen[parameter] = true;
        ta_syntax_node call_node;
        if (!ta_callback_call_node_at(syntax, reference->start, &call_node)) {
            usable[parameter] = false;
            continue;
        }
        uint32_t call_index = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count,
            sizeof *resolved->calls}, reference->start);
        if (call_index == TA_RESOLVE_NONE) {
            usable[parameter] = false;
            continue;
        }
        const ta_resolved_call *call = &resolved->calls[call_index];
        if (call->start != reference->start || call->reference != index || call->function != own ||
            call->first != call->end || call->construct || call->optional || call->tagged || call->direct_eval) {
            usable[parameter] = false;
            continue;
        }
        ta_callback_arguments arguments;
        if (!ta_callback_call_arguments(&call_node, &arguments) || arguments.spread ||
            arguments.total > TA_SOURCE_PARAMETERS) {
            usable[parameter] = false;
            continue;
        }
    }
    for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
        if (!usable[parameter] || !seen[parameter]) continue;
        out->parameters[out->count] = (uint8_t)parameter;
        out->bindings[out->count++] = bindings[parameter];
    }
    if (out->count != 0) out->state = 1;
    return true;
}

/* The outer bindings a callback body captures, in reference order, as the closure path binds them. */
static bool ta_callback_collect_captures(const ta_callback_region *region, ta_callback_capture_list *out)
{
    const ta_resolved_source *resolved = region->resolved;
    out->count = 0;
    for (uint32_t index = ta_tree_first_reference(resolved, region->start);
         index < resolved->reference_count && resolved->references[index].start < region->end; ++index) {
        const ta_resolved_reference *reference = &resolved->references[index];
        uint32_t binding = reference->binding;
        if (binding == TA_RESOLVE_NONE || binding >= resolved->binding_count) continue;
        const ta_resolved_binding *entry = &resolved->bindings[binding];
        const ta_resolved_scope *scope = &resolved->scopes[entry->scope];
        if (scope->kind == TA_SCOPE_MODULE) continue;
        bool inside = scope->start >= region->start && scope->start < region->end &&
            (scope->function != region->caller_function ||
             (scope->function != TA_RESOLVE_NONE && resolved->functions[scope->function].start >= region->start));
        if (inside) continue;
        if (!entry->captured) return false;
        bool seen = false;
        for (uint32_t at = 0; at < out->count && !seen; ++at) seen = out->entries[at].binding == binding;
        if (seen) continue;
        if (out->count == TA_SOURCE_PARAMETERS) return false;
        out->entries[out->count++] = (ta_callback_capture){.binding = binding, .source = 0};
    }
    return true;
}

static bool ta_callback_candidate_make(const ta_callback_candidate_request *request, ta_callback_candidate *out)
{
    ta_compilation *compilation = request->unit->compilation;
    *out = (ta_callback_candidate){0};
    uint32_t function = ta_callback_resolved_function(request->resolved, request->argument_start,
        request->argument_symbol);
    if (function == TA_RESOLVE_NONE) return true;
    const ta_resolved_function *resolved_function = &request->resolved->functions[function];
    if (resolved_function->parent != request->caller_function || resolved_function->start != request->argument_start ||
        resolved_function->end != request->argument_end ||
        (resolved_function->form != TA_FORM_ARROW && resolved_function->form != TA_FORM_FUNCTION) ||
        resolved_function->reads_receiver || resolved_function->sees_eval || resolved_function->nests) return true;
    uint32_t closure = ta_closure_made_at(request->program, &(ta_closure_site){request->source,
        request->argument_start, UINT32_MAX});
    if (closure == 0 || closure > request->program->closure_count) return true;
    const ta_lexical *lexical = request->program->closures[closure - 1];
    if (lexical->method || lexical->home || lexical->initializer || lexical->static_block || lexical->implicit_derived ||
        lexical->auto_accessor || lexical->fields != NULL || lexical->frame_uses != 0 || lexical->names_this ||
        lexical->arrow_arguments || lexical->eval_frame) return true;
    if (!lexical->arrow && lexical->source.callable_kind != TA_JS_CONSTRUCTOR) return true;
    if (!lexical->arrow && lexical->source.name.length != 0) return true;
    const ta_function *callback = &lexical->source;
    if (callback->generator || callback->async || callback->async_generator || callback->names_arguments ||
        callback->parameter_count > TA_SOURCE_PARAMETERS || !ta_plain_parameters(callback) ||
        callback->text_start != request->argument_start || callback->text_end != request->argument_end) return true;
    ta_callback_region region = {request->resolved, request->caller_function, request->argument_start,
        request->argument_end};
    if (!ta_callback_collect_captures(&region, &out->captures)) return compilation->status == TA_TINYSCRIPT_OK;
    if (callback->parameter_count + out->captures.count > TA_SOURCE_PARAMETERS) return true;
    for (uint32_t at = 0; at < out->captures.count; ++at) out->captures.entries[at].source = request->source;
    out->specialization = (ta_callback_specialization){.parameter = (uint8_t)(request->parameter + 1),
        .formal_binding = request->formal_binding, .callback_source = request->source,
        .callback_start = request->argument_start, .callback_closure = closure,
        .callback_parameters = (uint8_t)callback->parameter_count,
        .environment_count = out->captures.count, .capture_count = out->captures.count};
    return true;
}

/* Walk each source once and collect the call edges whose arguments pass a proven inline callback. */
bool ta_callback_plan_edges(const ta_callback_plan_request *plan)
{
    if (plan == NULL || plan->targets == NULL || plan->edges == NULL) return false;
    ta_callback_target_cache *targets = plan->targets;
    ta_callback_edge **edges = plan->edges;
    if (targets->unit == NULL || targets->program == NULL) return false;
    const ta_tree_unit *unit = targets->unit;
    ta_program *program = targets->program;
    /* Fill the sparse target cache before holding any source tree for the walk: analyzing a target
     * holds its source's tree, which would replace the tree a live cursor walks. */
    for (uint32_t source = 0; source < unit->compilation->source_count; ++source) {
        const ta_source_facts *facts = program->sources[source];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        if (resolved->flow.call_target == NULL) continue;
        for (uint32_t call_index = 0; call_index < resolved->call_count; ++call_index) {
            const ta_resolved_call *call = &resolved->calls[call_index];
            if (call->construct || call->optional || call->tagged || call->direct_eval || call->first != call->end) continue;
            uint32_t binding = resolved->flow.call_target[call_index];
            if (binding == TA_RESOLVE_NONE) continue;
            uint32_t target = ta_callable_definition((ta_callable_source){program, source, resolved}, binding);
            if (target == UINT32_MAX || target >= program->definitions) continue;
            ta_callback_target_for(targets, target);
            if (targets->failed) return false;
        }
    }
    for (uint32_t source = 0; source < unit->compilation->source_count; ++source) {
        const ta_source_facts *facts = program->sources[source];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        if (resolved->flow.call_target == NULL) continue;
        if (!ta_tree_hold(unit, source)) {
            if (unit->compilation->status != TA_TINYSCRIPT_OK) return false;
            continue;
        }
        ta_syntax_node root = {&ta_tree_held(unit)->syntax, {0}};
        tinyparse_tree_cursor_init(&root.storage, root.syntax->tree);
        ta_node_walk walk;
        ta_walk_begin(&walk, &root);
        for (bool skip = false; ta_walk_next(&walk, skip);) {
            skip = false;
            if (ta_node_symbol(&walk.node) != TA_GRAMMAR_member_or_call) continue;
            ta_syntax_node head;
            if (!ta_callback_field(&walk.node, TA_GRAMMAR_FIELD_head, &head) ||
                ta_node_symbol(&head) != TA_GRAMMAR_identifier) continue;
            uint32_t call_start = ta_node_start(&head);
            uint32_t call_index = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count,
                sizeof *resolved->calls}, call_start);
            if (call_index == TA_RESOLVE_NONE || resolved->calls[call_index].start != call_start) continue;
            const ta_resolved_call *call = &resolved->calls[call_index];
            if (call->construct || call->optional || call->tagged || call->direct_eval || call->first != call->end) continue;
            uint32_t binding = resolved->flow.call_target[call_index];
            if (binding == TA_RESOLVE_NONE) continue;
            uint32_t target = ta_callable_definition((ta_callable_source){program, source, resolved}, binding);
            if (target == UINT32_MAX || target >= program->definitions) continue;
            const ta_callback_target *info = ta_callback_target_for(targets, target);
            if (targets->failed) return false;
            if (info == NULL || info->state != 1) continue;
            ta_callback_arguments arguments;
            if (!ta_callback_call_arguments(&walk.node, &arguments) || arguments.spread ||
                arguments.total > TA_SOURCE_PARAMETERS || arguments.total > program->arity) continue;
            ta_callback_candidate candidates[TA_SOURCE_PARAMETERS];
            uint32_t candidate_count = 0, environment = 0;
            for (uint32_t index = 0; index < info->count; ++index) {
                uint8_t parameter = info->parameters[index];
                if (parameter >= arguments.total) continue;
                uint16_t symbol = arguments.symbols[parameter];
                if (symbol != TA_GRAMMAR_arrow_function && symbol != TA_GRAMMAR_function_expression) continue;
                ta_callback_candidate_request request = {unit, program, resolved, source, call->function,
                    arguments.starts[parameter], arguments.ends[parameter], symbol, parameter, info->bindings[index]};
                ta_callback_candidate *candidate = &candidates[candidate_count];
                if (!ta_callback_candidate_make(&request, candidate)) return false;
                if (candidate->specialization.callback_closure == 0) continue;
                if (program->functions[target].parameter_count + environment + candidate->captures.count > TA_SOURCE_PARAMETERS)
                    continue;
                environment += candidate->captures.count;
                ++candidate_count;
            }
            if (candidate_count == 0) continue;
            ta_callback_edge *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_callback_edge));
            ta_callback_specialization *callbacks = ta_allocate(program->scratch,
                (size_t)candidate_count * sizeof *callbacks, _Alignof(ta_callback_specialization));
            if (edge == NULL || callbacks == NULL) return true;
            *edge = (ta_callback_edge){.next = *edges, .source = source, .call = call_index, .target = target,
                .callback_count = (uint8_t)candidate_count, .callbacks = callbacks};
            for (uint32_t index = 0; index < candidate_count; ++index) {
                callbacks[index] = candidates[index].specialization;
                if (callbacks[index].capture_count == 0) continue;
                ta_callback_capture *captures = ta_allocate(program->scratch,
                    (size_t)callbacks[index].capture_count * sizeof *captures, _Alignof(ta_callback_capture));
                if (captures == NULL) return true;
                ta_copy(captures, candidates[index].captures.entries,
                    (size_t)callbacks[index].capture_count * sizeof *captures);
                callbacks[index].captures = captures;
            }
            *edges = edge;
        }
    }
    return true;
}

const ta_callback_specialization *ta_callback_expression_for(const ta_tree_lowering *lowering, uint32_t start)
{
    const ta_specialization_plans *state = lowering->program->specializations;
    for (const ta_call_specialization *plan = state != NULL ? state->call_specializations : NULL; plan != NULL; plan = plan->next) {
        if ((plan->flags & TA_SPECIALIZATION_CALLBACK) == 0 || plan->callbacks == NULL || plan->callback_count == 0) continue;
        for (uint32_t index = 0; index < plan->callback_count; ++index) {
            const ta_callback_specialization *specialization = &plan->callbacks[index];
            if (specialization->callback_entry != 0 && specialization->callback_source == lowering->place->source_index &&
                specialization->callback_start == start) return specialization;
        }
    }
    return NULL;
}

const ta_callback_specialization *ta_callback_formal_for(const ta_tree_lowering *lowering, uint32_t binding)
{
    const ta_specialization_variant *spec = lowering->body->function->specialization;
    if (spec == NULL || spec->callbacks == NULL) return NULL;
    for (uint32_t index = 0; index < spec->callback_count; ++index)
        if (spec->callbacks[index].callback_entry != 0 && spec->callbacks[index].formal_binding == binding)
            return &spec->callbacks[index];
    return NULL;
}

const ta_tree_callback_env *ta_callback_env_find(const ta_tree_lowering *lowering,
                                                 const ta_callback_specialization *specialization)
{
    for (uint32_t index = 0; index < lowering->callback_env_count; ++index)
        if (lowering->callback_envs[index].specialization == specialization) return &lowering->callback_envs[index];
    return NULL;
}

void ta_callback_env_release(ta_tree_lowering *lowering, const ta_callback_specialization *specialization)
{
    for (uint32_t index = 0; index < lowering->callback_env_count; ++index)
        if (lowering->callback_envs[index].specialization == specialization) {
            uint32_t last = lowering->callback_env_count - 1;
            if (index != last) lowering->callback_envs[index] = lowering->callback_envs[last];
            lowering->callback_envs[last] = (ta_tree_callback_env){0};
            --lowering->callback_env_count;
            return;
        }
}

static uint32_t ta_callback_undefined(ta_ir *ir)
{
    return ta_ir_i64_const(ir, (ta_ir_i64_const_fields){.i64 = ta_tag_prefix(TA_VOID), .type = TA_DYNAMIC});
}

uint32_t ta_tree_callback_expression(ta_tree_lowering *lowering, const ta_callback_specialization *specialization)
{
    if (lowering->callback_env_count == lowering->callback_env_capacity) {
        ta_tree_callback_env *grown = ta_tree_grow_table(lowering,
            (ta_tree_growth){lowering->callback_envs, lowering->callback_env_count,
                &lowering->callback_env_capacity, sizeof *grown});
        if (grown == NULL) return 0;
        lowering->callback_envs = grown;
    }
    ta_tree_callback_env *environment = &lowering->callback_envs[lowering->callback_env_count];
    *environment = (ta_tree_callback_env){.specialization = specialization, .count = specialization->capture_count};
    ta_ir *ir = &lowering->ir;
    uint32_t steps[TA_SOURCE_PARAMETERS + 1], count = 0;
    for (uint32_t index = 0; index < specialization->capture_count; ++index) {
        uint32_t cell = ta_tree_capture_cell_for(lowering, specialization->captures[index].binding);
        if (cell == 0) return 0;
        uint32_t slot = ta_tree_take_temporary(lowering, TA_BOOLEAN);
        if (slot == UINT32_MAX) return 0;
        environment->slots[index] = slot;
        steps[count++] = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_BOOLEAN, .value = cell});
    }
    ++lowering->callback_env_count;
    if (count == 0) return ta_callback_undefined(ir);
    steps[count++] = ta_callback_undefined(ir);
    uint32_t sequence = ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = TA_DYNAMIC, .body = {steps, count}});
    return ir->failed ? 0 : sequence;
}

uint32_t ta_argument_snapshot_add(const ta_argument_snapshot_request *request)
{
    ta_tree_lowering *lowering = request->lowering;
    ta_argument_snapshot *snapshot = request->snapshot;
    ta_ir *ir = &lowering->ir;
    uint32_t value = request->value;
    if (value == 0 || value >= ir->count) return UINT32_MAX;
    uint8_t type = ir->nodes[value].type;
    if (type == TA_IR_NEVER || type == TA_F32 || type == TA_I64) return UINT32_MAX;
    if (type == TA_VOID) {
        value = ta_ir_box(ir, value, 0);
        type = TA_DYNAMIC;
        if (value == 0) return UINT32_MAX;
    }
    if (snapshot->count >= TA_ARGUMENT_SNAPSHOT_MAX) return UINT32_MAX;
    uint32_t slot = request->slot;
    if (slot == UINT32_MAX) {
        slot = ta_tree_take_temporary(lowering, type);
        if (slot == UINT32_MAX) return UINT32_MAX;
    }
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = type, .value = value});
    if (set == 0 || ir->failed) return UINT32_MAX;
    snapshot->steps[snapshot->step_count++] = set;
    uint32_t index = snapshot->count++;
    snapshot->slots[index] = slot;
    snapshot->types[index] = type;
    return index;
}

uint32_t ta_argument_snapshot_read(const ta_argument_snapshot *snapshot, ta_tree_lowering *lowering, uint32_t index)
{
    return ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = snapshot->slots[index],
        .type = snapshot->types[index]});
}

uint32_t ta_argument_snapshot_wrap(const ta_argument_snapshot_wrap_request *request)
{
    ta_tree_lowering *lowering = request->lowering;
    const ta_argument_snapshot *snapshot = request->snapshot;
    uint32_t call = request->call;
    if (call == 0 || lowering->ir.failed) return 0;
    if (snapshot->step_count == 0) return call;
    uint32_t steps[TA_ARGUMENT_SNAPSHOT_MAX + 1];
    for (uint32_t index = 0; index < snapshot->step_count; ++index) steps[index] = snapshot->steps[index];
    steps[snapshot->step_count] = call;
    return ta_ir_sequence(&lowering->ir, (ta_ir_sequence_fields){.type = lowering->ir.nodes[call].type,
        .site = request->site, .body = {steps, snapshot->step_count + 1}});
}

static uint32_t ta_callback_handle_from_dynamic(ta_tree_lowering *lowering, const ta_callback_handle_request *request)
{
    ta_ir *ir = &lowering->ir;
    uint32_t read = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = request->slot, .type = TA_DYNAMIC});
    uint32_t guard = ta_ir_tag_guard(ir, read, request->want);
    uint32_t wrong = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_EQZ, .type = TA_BOOLEAN, .operand = guard});
    uint32_t trap = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
    uint32_t check = ta_ir_if(ir, (ta_ir_if_fields){.type = TA_VOID, .condition = wrong,
        .consequent = ta_ir_then(ir, (ta_ir_then_fields){.body = {&trap, 1}})});
    uint32_t raw = ta_ir_local_get(ir, (ta_ir_local_get_fields){.local = request->slot, .type = TA_DYNAMIC});
    uint32_t unboxed = ta_ir_unary(ir, (ta_ir_unary_fields){.opcode = TA_IR_OP_I32_WRAP_I64,
        .type = request->want, .operand = raw});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = request->want, .body = {(uint32_t[]){check, unboxed}, 2}});
}

static uint32_t ta_callback_handle_from_value(ta_tree_lowering *lowering, const ta_callback_value_request *request)
{
    ta_ir *ir = &lowering->ir;
    uint32_t slot = ta_tree_take_temporary(lowering, TA_DYNAMIC);
    if (slot == UINT32_MAX) return 0;
    uint32_t set = ta_ir_local_set(ir, (ta_ir_local_set_fields){.local = slot, .variable = TA_DYNAMIC,
        .value = request->value});
    uint32_t converted = ta_callback_handle_from_dynamic(lowering, &(ta_callback_handle_request){
        .slot = slot, .want = request->want});
    return ta_ir_sequence(ir, (ta_ir_sequence_fields){.type = request->want,
        .body = {(uint32_t[]){set, converted}, 2}});
}

uint32_t ta_tree_callback_value(const ta_callback_value_request *request)
{
    ta_tree_lowering *lowering = request->lowering;
    uint32_t value = request->value;
    uint8_t got = request->got, want = request->want;
    if (value == 0) return 0;
    ta_ir *ir = &lowering->ir;
    if (got == want) return value;
    if (want == TA_DYNAMIC) {
        if (got == TA_IR_NEVER) return 0;
        return ta_ir_box(ir, value, request->site);
    }
    if (want == TA_NUMBER || want == TA_BOOLEAN || want == TA_STRING)
        return ta_tree_assert_scalar(lowering, value, want);
    if (got == TA_DYNAMIC) return ta_callback_handle_from_value(lowering, request);
    uint32_t trap = ta_ir_unreachable(ir, (ta_ir_unreachable_fields){0});
    uint32_t body[2] = {value, trap};
    return ta_ir_block(ir, (ta_ir_block_fields){.type = want, .body = {body, 2}});
}

static uint8_t ta_callback_result_contract(const ta_function *callee)
{
    if (callee->generator || callee->async) return 0;
    uint8_t contract = callee->result_contract;
    return contract == TA_NUMBER || contract == TA_BOOLEAN || contract == TA_STRING ? contract : 0;
}

uint32_t ta_tree_callback_formal_call(ta_tree_lowering *lowering, const ta_tree_frame *frame,
                                      const ta_callback_specialization *specialization)
{
    ta_program *program = lowering->program;
    if (specialization->callback_entry == 0 || specialization->callback_entry >= program->function_count) return 0;
    const ta_function *entry = &program->functions[specialization->callback_entry];
    ta_ir_children values = ta_tree_values(lowering, frame);
    uint32_t site = ta_tree_site(lowering, &frame->node);
    ta_argument_snapshot snapshot = {0};
    for (uint32_t index = 0; index < values.count; ++index)
        if (ta_argument_snapshot_add(&(ta_argument_snapshot_request){.lowering = lowering, .snapshot = &snapshot,
                .value = values.nodes[index], .slot = UINT32_MAX}) == UINT32_MAX) return 0;
    uint32_t arguments[TA_SOURCE_PARAMETERS], count = 0;
    for (uint32_t parameter = 0; parameter < specialization->callback_parameters; ++parameter) {
        uint32_t value = parameter < snapshot.count ? ta_argument_snapshot_read(&snapshot, lowering, parameter) :
            ta_callback_undefined(&lowering->ir);
        uint8_t got = parameter < snapshot.count ? snapshot.types[parameter] : TA_DYNAMIC;
        uint8_t want = parameter < TA_MAX_PARAMETERS ? entry->parameter_types[parameter] : TA_DYNAMIC;
        value = ta_tree_callback_value(&(ta_callback_value_request){lowering, value, got, want, site});
        if (value == 0) return 0;
        arguments[count++] = value;
    }
    for (uint32_t capture = 0; capture < specialization->capture_count; ++capture) {
        if (count == TA_SOURCE_PARAMETERS) return 0;
        uint32_t slot = (uint32_t)specialization->environment_base + capture;
        if (slot >= lowering->body->function->parameter_count) return 0;
        arguments[count++] = ta_ir_local_get(&lowering->ir, (ta_ir_local_get_fields){.local = slot, .type = TA_BOOLEAN});
    }
    if (count != entry->parameter_count) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t made = ta_ir_call_definition(ir, (ta_ir_call_definition_fields){
        .definition = specialization->callback_entry, .type = entry->result_type, .site = site,
        .arguments = {arguments, count}});
    uint8_t contract = ta_callback_result_contract(entry);
    if (contract != 0) {
        made = ta_tree_assert_scalar(lowering, made, contract);
        if (made == 0) return 0;
    }
    return ta_argument_snapshot_wrap(&(ta_argument_snapshot_wrap_request){lowering, &snapshot, made, site});
}

uint32_t ta_tree_callback_closure(ta_tree_lowering *lowering, const ta_callback_specialization *specialization)
{
    ta_program *program = lowering->program;
    if (specialization == NULL || specialization->callback_closure == 0 ||
        specialization->callback_closure > program->closure_count) return 0;
    ta_lexical *fn = program->closures[specialization->callback_closure - 1];
    uint32_t definition = program->definitions + specialization->callback_closure - 1;
    if (!ta_address_definition(lowering->body, definition)) return 0;
    if (specialization->capture_count > fn->capture_capacity ||
        (specialization->capture_count != 0 && fn->captures == NULL)) return 0;
    ta_ir *ir = &lowering->ir;
    uint32_t count = ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.type = TA_BOOLEAN});
    uint32_t arguments[2] = {
        ta_ir_i32_const(ir, (ta_ir_i32_const_fields){.i32 = (int32_t)(TA_FIRST_GUEST_SLOT + definition), .type = TA_BOOLEAN}),
        count};
    uint32_t closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_NEW,
        .type = TA_FUNCTION, .arguments = {arguments, 2}});
    if (closure == 0 || count == 0) return 0;
    const ta_resolved_source *resolved = lowering->resolved;
    for (uint32_t index = 0; index < specialization->capture_count; ++index) {
        uint32_t binding = specialization->captures[index].binding;
        if (binding >= resolved->binding_count) return 0;
        uint32_t cell = ta_tree_capture_cell_for(lowering, binding);
        if (cell == 0) return 0;
        fn->captures[index] = (ta_capture){.name = resolved->bindings[binding].name, .binding = binding};
        uint32_t captured[2] = {closure, cell};
        closure = ta_ir_call_intrinsic(ir, (ta_ir_call_intrinsic_fields){.intrinsic = TA_INTRINSIC_CLOSURE_CAPTURE,
            .type = TA_FUNCTION, .arguments = {captured, 2}});
        if (closure == 0) return 0;
    }
    fn->capture_count = specialization->capture_count;
    ir->nodes[count].bits = fn->capture_count + (fn->home ? 1u : 0u);
    return closure;
}

bool ta_tree_callback_fallback(ta_tree_lowering *lowering, const ta_tree_frame *frame,
                               const ta_callback_specialization *specialization)
{
    if (ta_callback_env_find(lowering, specialization) == NULL) return true;
    if (specialization->parameter == 0 || frame == NULL) return false;
    uint32_t index = (uint32_t)specialization->parameter - 1;
    if (frame->values + index >= lowering->value_count) return false;
    uint32_t closure = ta_tree_callback_closure(lowering, specialization);
    if (closure == 0) {
        lowering->ir.failed = true;
        return false;
    }
    lowering->values[frame->values + index] = closure;
    ta_callback_env_release(lowering, specialization);
    return true;
}
