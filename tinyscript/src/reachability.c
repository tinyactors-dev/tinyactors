/* Whole-function reachability after every body is lowered and validated: observable roots,
 * surviving direct call fixups and function-value uses by physical emitted body. */
#include "compiler-internal.h"

typedef struct {
    ta_compilation *compilation;
    ta_program *program;
    bool *reachable;
    uint32_t *work;
    uint32_t work_count;
    uint32_t old_count;
} ta_reach;

typedef struct {
    ta_call_site *calls;
    ta_value_use *uses;
} ta_reach_edges;

typedef struct {
    ta_program *program;
    uint32_t old_count, new_count;
    uint32_t *remap;
    const ta_reach_edges *edges;
    uint32_t old_intrinsics;
} ta_compact;

static void ta_reach_mark(ta_reach *reach, uint32_t index)
{
    if (index >= reach->old_count || reach->reachable[index]) return;
    reach->reachable[index] = true;
    reach->work[reach->work_count++] = index;
}

/* A definition or closure value names its table entry, which is either its direct body or its
 * generic entry. */
static bool ta_reach_target(ta_reach *reach, uint32_t target)
{
    ta_program *program = reach->program;
    if (target >= program->definitions + program->closure_count) return false;
    uint32_t slot = TA_FIRST_GUEST_SLOT + target;
    if (slot < program->table_count && program->table_functions[slot] != 0) {
        uint32_t ref = program->table_functions[slot];
        if (ref > reach->old_count) return false;
        ta_reach_mark(reach, ref - 1);
        return true;
    }
    if (target < program->definitions && target < reach->old_count) {
        ta_reach_mark(reach, target);
        return true;
    }
    return false;
}

static bool ta_reach_root(ta_reach *reach, uint32_t one_based)
{
    if (!one_based) return true;
    if (one_based > reach->old_count) return false;
    ta_reach_mark(reach, one_based - 1);
    return true;
}

/* The dispatch section names the property drivers and native entry together. */
static bool ta_reach_dispatch(ta_reach *reach)
{
    ta_program *program = reach->program;
    if (!ta_reach_root(reach, program->definition_driver) || !ta_reach_root(reach, program->own_value_driver) ||
        !ta_reach_root(reach, program->iterable_driver)) return false;
    if (program->table_count > 1 && !ta_reach_root(reach, program->table_functions[1])) return false;
    for (uint32_t slot = 0; slot < program->intrinsic_count; ++slot) {
        unsigned id = program->intrinsics[slot];
        if (program->intrinsic_slots[slot] && id < TA_ALL_INTRINSICS && !ta_reach_root(reach, program->coercions[id])) return false;
    }
    return true;
}

static bool ta_reach_mark_roots(ta_reach *reach)
{
    ta_program *program = reach->program;
    if (!ta_reach_root(reach, program->start_function) || !ta_reach_root(reach, program->module_body)) return false;
    /* ta_address_namespace records each namespace's function values on the body
     * that constructs it. Only host-visible exports are unconditional roots. */
    const bool *surfaces = ta_export_surfaces(reach->compilation, program, false);
    if (!surfaces) return false;
    for (uint32_t i = 0; i < reach->old_count; ++i) {
        const ta_function *fn = &program->functions[i];
        if (fn->exported && (fn->script || fn->source >= reach->compilation->source_count || surfaces[fn->source]))
            ta_reach_mark(reach, i);
    }
    /* A named forwarder on a visible surface exposes only its resolved definition. */
    for (const ta_export_entry *entry = program->exports; entry; entry = entry->next) {
        if (entry->type || entry->name.length == 0 || !surfaces[entry->source]) continue;
        ta_resolution resolved = ta_resolve_export(program, entry->source, entry->name);
        if (resolved.kind == TA_RESOLVED_LIMIT) return false;
        if (resolved.kind == TA_RESOLVED_VALUE && !resolved.binding && resolved.function != UINT32_MAX &&
            !ta_reach_target(reach, resolved.function)) return false;
    }
    for (uint32_t slot = 0; slot < TA_FIRST_GUEST_SLOT && slot < program->table_count; ++slot) {
        if (slot == 1) continue; /* Native entry: only with a surviving dispatcher or construct. */
        if (!ta_reach_root(reach, program->table_functions[slot])) return false;
    }
    return true;
}

/* Linking is complete. Regroup its fixups by physical owner without copying edges. */
static bool ta_reach_build_edges(ta_reach *reach, ta_reach_edges *edges)
{
    ta_program *program = reach->program;
    while (program->calls) {
        ta_call_site *call = program->calls;
        program->calls = call->previous;
        if (call->resolved == UINT32_MAX) continue;
        if (call->resolved >= program->intrinsic_count && call->resolved - program->intrinsic_count >= reach->old_count) return false;
        if (call->owner >= reach->old_count) return false;
        call->previous = edges[call->owner].calls;
        edges[call->owner].calls = call;
    }
    while (program->value_uses) {
        ta_value_use *use = program->value_uses;
        program->value_uses = use->previous;
        if (use->owner >= reach->old_count) return false;
        use->previous = edges[use->owner].uses;
        edges[use->owner].uses = use;
    }
    return true;
}

static bool ta_reach_walk(ta_reach *reach, const ta_reach_edges *edges)
{
    ta_program *program = reach->program;
    bool guest_value = false, coercible_import = false;
    for (uint32_t next = 0; next < reach->work_count; ++next) {
        uint32_t function = reach->work[next];
        const ta_function *fn = &program->functions[function];
        if ((fn->code_needs & TA_CODE_NEEDS_CONSTRUCT) && program->construct) ta_reach_mark(reach, program->construct);
        /* Construction can invoke Proxy traps. Follow the dispatcher's own dependencies once. */
        if (program->dispatch && ((fn->code_needs & TA_CODE_NEEDS_DISPATCH) ||
            (program->construct && function == program->construct))) ta_reach_mark(reach, program->dispatch);
        if (program->dispatch && function == program->dispatch && !ta_reach_dispatch(reach)) return false;
        for (const ta_call_site *call = edges[function].calls; call; call = call->previous) {
            uint32_t slot = call->resolved;
            if (slot >= program->intrinsic_count) ta_reach_mark(reach, slot - program->intrinsic_count);
            else if (!program->intrinsic_slots[slot]) {
                program->intrinsic_slots[slot] = 1;
                unsigned id = program->intrinsics[slot];
                if (id >= TA_ALL_INTRINSICS || !program->coercions[id]) continue;
                coercible_import = true;
                if (program->dispatch && reach->reachable[program->dispatch] &&
                    !ta_reach_root(reach, program->coercions[id])) return false;
            }
        }
        for (const ta_value_use *use = edges[function].uses; use; use = use->previous) {
            ta_namespace_plan *plan = use->namespace_plan;
            if (!plan) {
                /* A getter closure can run even without a call or coercion in its owner. */
                if (program->dispatch && use->target >= program->definitions) ta_reach_mark(reach, program->dispatch);
                guest_value = true;
                if (!ta_reach_target(reach, use->target)) return false;
                continue;
            }
            if (plan->reachable) continue;
            plan->reachable = true;
            for (uint32_t i = 0; i < plan->count; ++i) {
                uint32_t target = plan->exports[i].function;
                if (target == UINT32_MAX) continue;
                guest_value = true;
                if (!ta_reach_target(reach, target)) return false;
            }
        }
        /* ToPrimitive can invoke a named function. Either half may become reachable first. */
        if (program->dispatch && guest_value && coercible_import) ta_reach_mark(reach, program->dispatch);
    }
    return true;
}

static bool ta_remap_required(ta_compact *compact, uint32_t *index, uint32_t bias)
{
    if (*index == 0) return true;
    if (*index < bias) return false;
    uint32_t old = *index - bias;
    if (old >= compact->old_count) return false;
    uint32_t mapped = compact->remap[old];
    if (mapped == UINT32_MAX || (bias == 0 && mapped == 0)) return false;
    *index = mapped + bias;
    return true;
}

static bool ta_remap_optional(ta_compact *compact, uint32_t *index, uint32_t bias)
{
    if (*index == 0) return true;
    if (*index < bias) return false;
    uint32_t old = *index - bias;
    if (old >= compact->old_count) return false;
    uint32_t mapped = compact->remap[old];
    *index = mapped == UINT32_MAX ? 0 : mapped + bias;
    return true;
}

static bool ta_compact_tables(ta_compact *compact)
{
    ta_program *program = compact->program;
    for (uint32_t slot = 0; slot < program->table_count; ++slot) {
        uint32_t ref = program->table_functions[slot];
        if (!ref) continue;
        if (ref > compact->old_count) return false;
        uint32_t mapped = compact->remap[ref - 1];
        program->table_functions[slot] = mapped == UINT32_MAX ? 0 : mapped + 1;
    }
    return true;
}

static bool ta_compact_calls(ta_compact *compact)
{
    ta_program *program = compact->program;
    program->intrinsic_count = 0;
    for (uint32_t slot = 0; slot < compact->old_intrinsics; ++slot) {
        if (!program->intrinsic_slots[slot]) continue;
        program->intrinsic_slots[slot] = (uint16_t)program->intrinsic_count;
        program->intrinsics[program->intrinsic_count++] = program->intrinsics[slot];
    }
    for (uint32_t owner = 0; owner < compact->old_count; ++owner) {
        if (compact->remap[owner] == UINT32_MAX) continue;
        for (ta_call_site *call = compact->edges[owner].calls; call; call = call->previous) {
            uint32_t target;
            if (call->resolved < compact->old_intrinsics) {
                target = program->intrinsic_slots[call->resolved];
            } else {
                uint32_t old = call->resolved - compact->old_intrinsics;
                if (old >= compact->old_count || compact->remap[old] == UINT32_MAX) return false;
                target = program->intrinsic_count + compact->remap[old];
            }
            ta_patch_call(program, call, target);
        }
    }
    return true;
}

static bool ta_compact_roots(ta_compact *compact)
{
    ta_program *program = compact->program;
    if (program->target != TA_TINYSCRIPT_TARGET_WASM) return true;
    const ta_root_body *head = NULL;
    for (const ta_root_body *body = program->root_bodies; body; ) {
        const ta_root_body *next = body->previous;
        uint32_t old = body->owner;
        if (old >= compact->old_count || compact->remap[old] == UINT32_MAX) {
            body = next;
            continue;
        }
        if (body->code.data != program->functions[old].code.data ||
            body->code.length != program->functions[old].code.length) {
            body = next;
            continue;
        }
        ta_root_body *kept = (ta_root_body *)body;
        kept->previous = head;
        kept->owner = compact->remap[old];
        head = kept;
        body = next;
    }
    program->root_bodies = head;
    return true;
}

static bool ta_compact_program(ta_compact *compact)
{
    ta_program *program = compact->program;
    if (!ta_compact_tables(compact) || !ta_compact_calls(compact) || !ta_compact_roots(compact)) return false;
    if (!ta_remap_required(compact, &program->start_function, 1) || !ta_remap_required(compact, &program->module_body, 1)) return false;
    if (!ta_remap_optional(compact, &program->dispatch, 0) || !ta_remap_optional(compact, &program->construct, 0)) return false;
    if (program->dispatch) {
        if (!ta_remap_required(compact, &program->definition_driver, 1) || !ta_remap_required(compact, &program->own_value_driver, 1) ||
            !ta_remap_required(compact, &program->iterable_driver, 1)) return false;
    } else {
        program->definition_driver = 0;
        program->own_value_driver = 0;
        program->iterable_driver = 0;
    }
    for (uint32_t count = 0; count < TA_COMPACT_ARITIES; ++count)
        if (!ta_remap_optional(compact, &program->compact_dispatch[count], 0)) return false;
    for (uint32_t count = 0; count < TA_CLOSURE_ADAPTERS; ++count)
        if (!ta_remap_optional(compact, &program->closure_adapters[count], 1)) return false;
    for (unsigned id = 0; id < TA_ALL_INTRINSICS; ++id) {
        uint32_t adapter = program->coercions[id];
        if (!adapter) continue;
        if (!ta_remap_optional(compact, &adapter, 1) || adapter > UINT16_MAX) return false;
        program->coercions[id] = (uint16_t)adapter;
    }
    if (program->plans != NULL)
        for (uint32_t source = 0; source < program->source_capacity; ++source) {
            ta_module_plan *plan = &program->plans[source];
            if (!ta_remap_optional(compact, &plan->evaluator, 1) || !ta_remap_optional(compact, &plan->ready, 1) ||
                !ta_remap_optional(compact, &plan->synchronous, 1) || !ta_remap_optional(compact, &plan->steps, 1)) return false;
        }
    if (!ta_remap_optional(compact, &program->import_refusal, 1) ||
        !ta_remap_optional(compact, &program->import_missing, 1)) return false;
    for (ta_bc_position_site *site = program->bc_positions; site; site = site->previous)
        site->owner = site->owner < compact->old_count ? compact->remap[site->owner] : UINT32_MAX;
    for (uint32_t old = 0; old < compact->old_count; ++old) {
        uint32_t mapped = compact->remap[old];
        if (mapped != UINT32_MAX && mapped != old) program->functions[mapped] = program->functions[old];
    }
    program->function_count = compact->new_count;
    return true;
}

bool ta_prune_functions(ta_compilation *compilation, ta_program *program)
{
    uint32_t old_count = program->function_count;
    if (!old_count) return true;
    ta_arena *arena = program->scratch;
    size_t mark = arena->used;
    ta_reach reach = {.compilation = compilation, .program = program, .old_count = old_count};
    reach.reachable = ta_allocate(arena, (size_t)old_count + 1, _Alignof(bool));
    reach.work = ta_allocate(arena, ((size_t)old_count + 1) * sizeof *reach.work, _Alignof(uint32_t));
    bool pruned = reach.reachable && reach.work;
    if (pruned) {
        ta_zero(reach.reachable, (size_t)old_count + 1);
        pruned = ta_reach_mark_roots(&reach);
    }
    /* Linking consumed the id-to-slot map. Reuse it first as live marks and
     * then as the old-to-new slot map for call operands on both targets. */
    ta_zero(program->intrinsic_slots, sizeof program->intrinsic_slots);
    ta_reach_edges *edges = ta_allocate(arena, (size_t)old_count * sizeof *edges, _Alignof(ta_reach_edges));
    if (pruned && edges) {
        ta_zero(edges, (size_t)old_count * sizeof *edges);
        pruned = ta_reach_build_edges(&reach, edges) && ta_reach_walk(&reach, edges);
    } else pruned = false;
    if (pruned && reach.work_count != old_count) {
        /* The queue is drained. Reuse its storage for the old-to-new index map. */
        ta_compact compact = {.program = program, .old_count = old_count, .edges = edges, .remap = reach.work,
            .old_intrinsics = program->intrinsic_count};
        for (uint32_t old = 0; old < old_count; ++old)
            compact.remap[old] = reach.reachable[old] ? compact.new_count++ : UINT32_MAX;
        /* These zero-based driver indices reserve zero for absence. */
        bool collides = (program->dispatch && (program->dispatch >= old_count || compact.remap[program->dispatch] == 0)) ||
            (program->construct && (program->construct >= old_count || compact.remap[program->construct] == 0));
        for (uint32_t count = 0; count < TA_COMPACT_ARITIES; ++count) {
            uint32_t index = program->compact_dispatch[count];
            if (index && (index >= old_count || compact.remap[index] == 0)) collides = true;
        }
        if (!collides) pruned = ta_compact_program(&compact);
    }
    arena->used = mark;
    return pruned;
}
