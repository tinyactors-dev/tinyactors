/* Known nonescaping callbacks across non-inlined helpers: a call edge that passes an inline
 * callback for a formal the helper only ever calls directly gets a private helper variant and a
 * private callback entry variant. The caller evaluates the callback's capture cells where the
 * argument stands and passes their handles after the helper's own parameters; the helper variant
 * passes them on to the callback entry, whose prologue binds the captures to those hidden slots.
 * No closure object or generic dispatch is made, and mutable cells stay the same cells. */
#include "lower-tree.h"

typedef struct {
    uint32_t slot;
    uint8_t want;
} ta_callback_handle_request;

/* Whether every reference to the formal is a plain direct call of a helper's own body, or a
 * direct argument forwarded to a callee formal that is itself callback-capable. */
static bool ta_callback_target_analyze_at(const ta_callback_target_request *request, uint32_t depth)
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
    uint32_t bindings[TA_SOURCE_PARAMETERS], scope = resolved->functions[own].scope;
    bool usable[TA_SOURCE_PARAMETERS], seen[TA_SOURCE_PARAMETERS];
    const ta_resolved_relations *relations = &resolved->relations;
    bool resolved_parameters = relations->parameter_first != NULL && relations->parameter_count != NULL &&
        relations->parameters != NULL && own < resolved->function_count &&
        relations->parameter_count[own] == callee->parameter_count;
    for (uint32_t parameter = 0; parameter < callee->parameter_count; ++parameter) {
        bindings[parameter] = resolved_parameters ? relations->parameters[relations->parameter_first[own] + parameter] :
            TA_RESOLVE_NONE;
        usable[parameter] = false;
        seen[parameter] = false;
    }
    if (!resolved_parameters)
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
        uint32_t call_index = ta_resolve_find((ta_resolve_table){resolved->calls, resolved->call_count,
            sizeof *resolved->calls}, reference->start);
        if (call_index != TA_RESOLVE_NONE && call_index < resolved->call_count &&
            resolved->calls[call_index].start == reference->start) {
            const ta_resolved_call *call = &resolved->calls[call_index];
            if (call->reference != index || call->function != own || call->first != call->end ||
                call->construct || call->optional || call->tagged || call->direct_eval || call->spread ||
                call->argument_count > TA_SOURCE_PARAMETERS) {
                usable[parameter] = false;
                continue;
            }
            continue;
        }
        if (reference->call == TA_RESOLVE_NONE || reference->call >= resolved->call_count || depth >= 8) {
            usable[parameter] = false;
            continue;
        }
        const ta_resolved_call *forwarded = &resolved->calls[reference->call];
        if (forwarded->function != own || forwarded->construct || forwarded->optional || forwarded->tagged ||
            forwarded->direct_eval || forwarded->spread || forwarded->argument_count > TA_SOURCE_PARAMETERS) {
            usable[parameter] = false;
            continue;
        }
        uint32_t forwarded_target = forwarded->definition;
        if (forwarded_target == TA_RESOLVE_NONE || forwarded_target >= program->definitions ||
            (forwarded->first != forwarded->end && !ta_call_receiver_independent(program, forwarded_target))) {
            usable[parameter] = false;
            continue;
        }
        ta_callback_target forwarded_info = {0};
        ta_callback_target_analyze_at(&(ta_callback_target_request){unit, program, forwarded_target, &forwarded_info}, depth + 1);
        bool callback_formal = false;
        for (uint32_t at = 0; at < forwarded_info.count; ++at)
            if (forwarded_info.parameters[at] == reference->argument) {
                callback_formal = true;
                break;
            }
        if (forwarded_info.state != 1 || !callback_formal) {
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

bool ta_callback_target_analyze(const ta_callback_target_request *request)
{
    return ta_callback_target_analyze_at(request, 0);
}

/* Collect each call edge's proven inline callback arguments from the resolved facts: the linked
 * target definition, each inline arrow/function-expression argument's resolved function, closure
 * and deduped captures, and the target formal binding. */
bool ta_callback_plan_edges(const ta_callback_plan_request *plan)
{
    if (plan == NULL || plan->targets == NULL || plan->edges == NULL) return false;
    ta_callback_target_cache *targets = plan->targets;
    ta_callback_edge **edges = plan->edges;
    if (targets->unit == NULL || targets->program == NULL) return false;
    ta_program *program = targets->program;
    for (uint32_t source = 0; source < targets->unit->compilation->source_count; ++source) {
        const ta_source_facts *facts = program->sources[source];
        if (facts == NULL || facts->tree_facts == NULL) continue;
        const ta_resolved_source *resolved = &facts->tree_facts->resolved;
        for (uint32_t call_index = 0; call_index < resolved->call_count; ++call_index) {
            const ta_resolved_call *call = &resolved->calls[call_index];
            if (call->callback_count == 0 || call->spread || call->construct || call->optional ||
                call->tagged || call->direct_eval || call->argument_count > TA_SOURCE_PARAMETERS ||
                call->argument_count > program->arity) continue;
            uint32_t target = call->definition;
            if (target == TA_RESOLVE_NONE || target >= program->definitions) continue;
            const ta_callback_target *info = ta_callback_target_for(targets, target);
            if (targets->failed) return false;
            if (info == NULL || info->state != 1) continue;
            ta_callback_specialization candidates[TA_SOURCE_PARAMETERS];
            const ta_resolved_callback_argument *accepted[TA_SOURCE_PARAMETERS];
            uint32_t candidate_count = 0, environment = 0;
            for (uint32_t at = 0; at < call->callback_count; ++at) {
                const ta_resolved_callback_argument *entry =
                    &resolved->callback_arguments[call->callback_first + at];
                if (entry->closure == 0 || entry->closure > program->closure_count) continue;
                if (entry->function == TA_RESOLVE_NONE || entry->function >= resolved->function_count) continue;
                if (entry->parameters > TA_SOURCE_PARAMETERS || entry->capture_count > TA_SOURCE_PARAMETERS) continue;
                if (entry->kind != TA_RESOLVED_CALLBACK_ARROW && entry->kind != TA_RESOLVED_CALLBACK_FUNCTION) continue;
                uint32_t formal = info->count;
                for (uint32_t index = 0; index < info->count; ++index)
                    if (info->parameters[index] == entry->formal) {
                        formal = index;
                        break;
                    }
                if (formal == info->count || info->bindings[formal] != entry->formal_binding) continue;
                const ta_resolved_function *resolved_function = &resolved->functions[entry->function];
                if (resolved_function->parent != call->function ||
                    resolved_function->start != entry->start || resolved_function->end != entry->end ||
                    (resolved_function->form != TA_FORM_ARROW && resolved_function->form != TA_FORM_FUNCTION) ||
                    resolved_function->reads_receiver || resolved_function->sees_eval || resolved_function->nests) continue;
                const ta_lexical *lexical = program->closures[entry->closure - 1];
                if (lexical->method || lexical->home || lexical->initializer || lexical->static_block ||
                    lexical->implicit_derived || lexical->auto_accessor || lexical->fields != NULL ||
                    lexical->frame_uses != 0 || lexical->names_this || lexical->arrow_arguments ||
                    lexical->eval_frame) continue;
                if (!lexical->arrow && lexical->source.callable_kind != TA_JS_CONSTRUCTOR) continue;
                if (!lexical->arrow && lexical->source.name.length != 0) continue;
                const ta_function *callback = &lexical->source;
                if (callback->generator || callback->async || callback->async_generator || callback->names_arguments ||
                    callback->parameter_count > TA_SOURCE_PARAMETERS || !ta_plain_parameters(callback) ||
                    callback->parameter_count != entry->parameters ||
                    callback->text_start != entry->start || callback->text_end != entry->end) continue;
                if (callback->parameter_count + entry->capture_count > TA_MAX_PARAMETERS) continue;
                if (entry->capture_count != 0 &&
                    (resolved->callback_captures == NULL ||
                     entry->capture_first + entry->capture_count > resolved->callback_capture_count)) continue;
                if (program->functions[target].parameter_count + environment + entry->capture_count > TA_MAX_PARAMETERS)
                    continue;
                accepted[candidate_count] = entry;
                candidates[candidate_count++] = (ta_callback_specialization){
                    .parameter = (uint8_t)(entry->formal + 1),
                    .formal_binding = entry->formal_binding,
                    .callback_source = entry->source,
                    .callback_start = entry->start,
                    .callback_closure = entry->closure,
                    .callback_parameters = entry->parameters,
                    .environment_count = entry->capture_count,
                    .capture_count = entry->capture_count};
                environment += entry->capture_count;
            }
            if (candidate_count == 0) continue;
            ta_callback_edge *edge = ta_allocate(program->scratch, sizeof *edge, _Alignof(ta_callback_edge));
            ta_callback_specialization *callbacks = ta_allocate(program->scratch,
                (size_t)candidate_count * sizeof *callbacks, _Alignof(ta_callback_specialization));
            if (edge == NULL || callbacks == NULL) return false;
            for (uint32_t index = 0; index < candidate_count; ++index) {
                callbacks[index] = candidates[index];
                if (callbacks[index].capture_count == 0) continue;
                const ta_resolved_callback_argument *entry = accepted[index];
                ta_callback_capture *captures = ta_allocate(program->scratch,
                    (size_t)callbacks[index].capture_count * sizeof *captures, _Alignof(ta_callback_capture));
                if (captures == NULL) return false;
                for (uint32_t k = 0; k < callbacks[index].capture_count; ++k)
                    captures[k] = (ta_callback_capture){.binding = resolved->callback_captures[entry->capture_first + k].binding,
                        .source = resolved->callback_captures[entry->capture_first + k].source};
                callbacks[index].captures = captures;
            }
            *edge = (ta_callback_edge){.next = *edges, .source = source, .call = call_index, .target = target,
                .callback_count = (uint8_t)candidate_count, .callbacks = callbacks};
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

const ta_callback_specialization *ta_callback_forwarded_formal(const ta_tree_lowering *lowering,
    const ta_tree_frame *frame, const ta_callback_specialization *target)
{
    if (lowering == NULL || frame == NULL || target == NULL || target->parameter == 0) return NULL;
    tinyparse_tree_cursor_storage arguments = frame->node;
    tinyparse_tree_cursor *cursor = (tinyparse_tree_cursor *)&arguments;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return NULL;
    do {
        if (ta_symbol(lowering->syntax, cursor) == TA_GRAMMAR_arguments) break;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    if (ta_symbol(lowering->syntax, cursor) != TA_GRAMMAR_arguments) return NULL;
    if (!tinyparse_tree_cursor_goto_first_child(cursor)) return NULL;
    uint32_t ordinal = 0;
    do {
        ta_grammar_symbol symbol = ta_symbol(lowering->syntax, cursor);
        if (ta_trivia_symbol(symbol) || symbol == TA_GRAMMAR_TOKEN_LEFT_PARENTHESIS ||
            symbol == TA_GRAMMAR_TOKEN_RIGHT_PARENTHESIS || symbol == TA_GRAMMAR_TOKEN_COMMA) continue;
        if (ordinal++ != (uint32_t)target->parameter - 1) continue;
        if (symbol != TA_GRAMMAR_identifier) return NULL;
        uint32_t binding = ta_tree_binding_at(lowering, (const tinyparse_tree_cursor_storage *)cursor);
        const ta_callback_specialization *formal = binding == TA_RESOLVE_NONE ? NULL :
            ta_callback_formal_for(lowering, binding);
        if (formal == NULL || formal->capture_count != target->capture_count ||
            formal->callback_closure != target->callback_closure) return NULL;
        for (uint32_t at = 0; at < formal->capture_count; ++at)
            if (formal->captures[at].binding != target->captures[at].binding ||
                formal->captures[at].source != target->captures[at].source) return NULL;
        return formal;
    } while (tinyparse_tree_cursor_goto_next_sibling(cursor));
    return NULL;
}

static bool ta_callback_same_arrow(const ta_callback_specialization *left,
                                   const ta_callback_specialization *right)
{
    if (left == right) return true;
    if (left == NULL || right == NULL || left->callback_source != right->callback_source ||
        left->callback_start != right->callback_start || left->callback_closure != right->callback_closure ||
        left->capture_count != right->capture_count) return false;
    for (uint32_t at = 0; at < left->capture_count; ++at)
        if (left->captures[at].binding != right->captures[at].binding ||
            left->captures[at].source != right->captures[at].source) return false;
    return true;
}

const ta_tree_callback_env *ta_callback_env_find(const ta_tree_lowering *lowering,
                                                 const ta_callback_specialization *specialization)
{
    for (uint32_t index = 0; index < lowering->callback_env_count; ++index)
        if (lowering->callback_envs[index].specialization == specialization) return &lowering->callback_envs[index];
    for (uint32_t index = 0; index < lowering->callback_env_count; ++index)
        if (ta_callback_same_arrow(lowering->callback_envs[index].specialization, specialization))
            return &lowering->callback_envs[index];
    return NULL;
}

void ta_callback_env_release(ta_tree_lowering *lowering, const ta_callback_specialization *specialization)
{
    for (uint32_t pass = 0; pass < 2; ++pass)
        for (uint32_t index = 0; index < lowering->callback_env_count; ++index)
            if (pass != 0 ? ta_callback_same_arrow(lowering->callback_envs[index].specialization, specialization) :
                    lowering->callback_envs[index].specialization == specialization) {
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
    uint32_t arguments[TA_MAX_PARAMETERS], count = 0;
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
        if (count == TA_MAX_PARAMETERS) return 0;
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
