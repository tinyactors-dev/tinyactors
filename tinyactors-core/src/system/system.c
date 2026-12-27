/* system.c — system lifetime: one caller-owned region carved by a single
 * function in measure mode (ta_system_layout) and real mode (ta_system_init);
 * actor spawn/reclaim; relocation; snapshot/restore; inspection. */
#include <stddef.h>

#include "base/format.h"
#include "base/memory.h"
#include "base/output.h"
#include "system/system_internal.h"
#include "trace/record.h"

/* ---- configuration ------------------------------------------------------------------ */

/* Slab class size an object of n bytes occupies (see slab.c). */
static uint32_t slab_class(uint32_t n) {
    for (uint32_t c = 0;; c++) {
        uint32_t sz = (c & 1u) ? 24u << (c >> 1) : 16u << (c >> 1);
        if (sz >= n) return sz;
    }
}

/* `in` with every default filled in and every count clamped: the config a
 * system runs with. Without a view (the host, before it has an image)
 * instance_bytes stays as given: 0 derives it from each image's charts. */
void ta_system_config_normalize(const ta_image_view *view, const ta_system_config *in,
                                ta_system_config *config) {
    ta_memset(config, 0, sizeof *config);
    if (in)
        ta_memcpy(config, in, in->size && in->size < sizeof *config ? in->size : sizeof *config);
    config->size = sizeof *config;
    if (!config->last_serial) config->last_serial = UINT64_MAX;
    if (!config->max_actors) config->max_actors = 64;
    if (!config->max_events) config->max_events = 256;
    if (!config->max_timers) config->max_timers = 64;
    if (!config->workspaces) config->workspaces = 4;
    if (!config->max_requests) config->max_requests = 16;
    if (!config->outbox) config->outbox = 64;
    /* clamp counts before anything is derived from them: pool handles carry a
     * 24-bit index; actor and request handles also lend bit 23 to child
     * handles (external invoke tokens) */
    if (config->max_actors > TA_SYSTEM_MAX_ACTORS) config->max_actors = TA_SYSTEM_MAX_ACTORS;
    if (config->max_requests > TA_EXTERNAL_INVOKE_BIT - 2)
        config->max_requests = TA_EXTERNAL_INVOKE_BIT - 2;
    if (config->max_events > TA_POOL_MAX_CAPACITY) config->max_events = TA_POOL_MAX_CAPACITY;
    if (config->max_timers > TA_POOL_MAX_CAPACITY) config->max_timers = TA_POOL_MAX_CAPACITY;
    if (config->workspaces > TA_POOL_MAX_CAPACITY) config->workspaces = TA_POOL_MAX_CAPACITY;
    if (config->string_bytes > TA_SLAB_MAX_BYTES) config->string_bytes = TA_SLAB_MAX_BYTES;
    if (config->instance_bytes > TA_SLAB_MAX_BYTES) config->instance_bytes = TA_SLAB_MAX_BYTES;
    if (!config->quantum) config->quantum = 1000;
    if (!config->ticks_per_second) config->ticks_per_second = 1000000000ull;
    if (!config->string_bytes)
        config->string_bytes = TA_STRING_BYTES_BASE + config->max_actors * TA_STRING_BYTES_PER_ACTOR;
    /* tracing: on by default, at full detail (docs/adr/0006); off carves nothing */
    if (config->tracing != TA_TRACING_DISABLED) {
        config->tracing = TA_TRACING_ENABLED;
        if (!config->trace_bytes) config->trace_bytes = TA_TRACE_BYTES_DEFAULT;
        if (config->trace_bytes < TA_TRACE_BYTES_MIN) config->trace_bytes = TA_TRACE_BYTES_MIN;
        if (config->trace_bytes > 0x40000000u) config->trace_bytes = 0x40000000u;
        config->trace_bytes &= ~(TA_JOURNAL_ALIGN - 1);
        if (!config->trace_contexts) config->trace_contexts = config->max_events;
        if (config->trace_contexts > TA_POOL_MAX_CAPACITY)
            config->trace_contexts = TA_POOL_MAX_CAPACITY;
        if (!config->trace_rules) config->trace_rules = 16;
        if (config->trace_rules > 255) config->trace_rules = 255;
    } else {
        config->trace_bytes = config->trace_contexts = config->trace_rules = 0;
    }
    if (!config->instance_bytes && view) {
        uint32_t m = 0;
        for (uint32_t i = 0; i < view->chart_count; i++) {
            uint32_t s = ta_instance_layout_of(&view->charts[i]).size;
            if (s > m) m = s;
        }
        /* whole pages: a page holds TA_SLAB_PAGE / class instances, and the
         * rest of it is lost (24 B in a page of 96 B instances) */
        uint32_t per_page = TA_SLAB_PAGE / slab_class(m);
        if (!per_page) per_page = 1;
        uint64_t ib = ((uint64_t)config->max_actors + per_page - 1) / per_page * TA_SLAB_PAGE;
        config->instance_bytes = ib > TA_SLAB_MAX_BYTES ? TA_SLAB_MAX_BYTES : (uint32_t)ib;
    }
}

typedef struct carved {
    size_t header, actor_slots, actor_generations, event_slots, event_generations, timer_slots,
        timer_generations, heap_nodes, heap_positions, workspace_slots, workspace_generations,
        request_slots, request_generations;
    size_t slab_pages, slab_metadata, effects, effect_views, sessions, chart_datamodels,
        chart_contexts, chart_stats, trace_storage, context_slots, context_generations, rules,
        chart_points, actor_links, names, invocations;
    uint32_t workspace_size, page_count, session_capacity, name_capacity, invocation_capacity;
} carved;

static void carve(ta_arena *arena, const ta_image_view *view, const ta_system_config *config,
                  carved *o) {
    o->workspace_size = 0;
    for (uint32_t i = 0; i < view->chart_count; i++) {
        uint32_t s = ta_workspace_layout_of(&view->charts[i]).size;
        if (s > o->workspace_size) o->workspace_size = s;
    }
    o->page_count =
        (uint32_t)((config->instance_bytes + TA_SLAB_PAGE - 1) / TA_SLAB_PAGE +
                   (config->string_bytes + TA_SLAB_PAGE - 1) / TA_SLAB_PAGE + TA_SLAB_CLASSES);
    o->session_capacity = 16;
    while (o->session_capacity < config->max_actors * 2)
        o->session_capacity <<= 1;
    /* at most one running external invocation per request: a load of at most 1/2 */
    o->invocation_capacity = 16;
    while (o->invocation_capacity < config->max_requests * 2)
        o->invocation_capacity <<= 1;
    /* at most one name per actor: a load of at most 4/5 */
    o->name_capacity = 16;
    while (o->name_capacity < config->max_actors + config->max_actors / 4)
        o->name_capacity <<= 1;
    o->header = ta_arena_alloc(arena, sizeof(ta_system), TA_ALIGN_MAX);
    o->actor_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(sizeof(ta_actor), config->max_actors), TA_ALIGN_MAX);
    o->actor_generations = ta_arena_alloc(arena, config->max_actors, 1);
    o->actor_links =
        ta_arena_alloc(arena, sizeof(ta_actor_links) * (size_t)config->max_actors, TA_ALIGN_MAX);
    o->names = ta_arena_alloc(arena, sizeof(uint32_t) * (size_t)o->name_capacity, 4);
    o->event_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(sizeof(ta_event), config->max_events), TA_ALIGN_MAX);
    o->event_generations = ta_arena_alloc(arena, config->max_events, 1);
    o->timer_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(sizeof(ta_timer), config->max_timers), TA_ALIGN_MAX);
    o->timer_generations = ta_arena_alloc(arena, config->max_timers, 1);
    o->heap_nodes = ta_arena_alloc(arena, ta_heap_nodes_bytes(config->max_timers), TA_ALIGN_MAX);
    o->heap_positions = ta_arena_alloc(arena, ta_heap_position_bytes(config->max_timers), 4);
    o->workspace_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(o->workspace_size, config->workspaces), TA_ALIGN_MAX);
    o->workspace_generations = ta_arena_alloc(arena, config->workspaces, 1);
    o->request_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(sizeof(ta_request), config->max_requests), TA_ALIGN_MAX);
    o->request_generations = ta_arena_alloc(arena, config->max_requests, 1);
    o->slab_pages = ta_arena_alloc(arena, ta_slab_pages_bytes(o->page_count), TA_ALIGN_MAX);
    o->slab_metadata = ta_arena_alloc(arena, ta_slab_metadata_bytes(o->page_count), TA_ALIGN_MAX);
    o->effects = ta_arena_alloc(arena, sizeof(ta_effect_record) * config->outbox, TA_ALIGN_MAX);
    o->effect_views = ta_arena_alloc(arena, sizeof(ta_effect) * config->outbox, TA_ALIGN_MAX);
    o->sessions = ta_arena_alloc(arena, sizeof(uint32_t) * o->session_capacity, 4);
    o->invocations = ta_arena_alloc(arena, sizeof(uint32_t) * o->invocation_capacity, 4);
    o->chart_datamodels = ta_arena_alloc(arena, view->chart_count, 1);
    o->chart_contexts = ta_arena_alloc(arena, sizeof(void *) * view->chart_count, TA_ALIGN_MAX);
    o->chart_stats =
        ta_arena_alloc(arena, sizeof(ta_chart_stats) * view->chart_count, TA_ALIGN_MAX);
    /* tracing (0 bytes when it is off) */
    o->trace_storage = ta_arena_alloc(arena, config->trace_bytes, TA_ALIGN_MAX);
    o->context_slots = ta_arena_alloc(
        arena, ta_pool_slots_bytes(sizeof(ta_trace_entry), config->trace_contexts), TA_ALIGN_MAX);
    o->context_generations = ta_arena_alloc(arena, config->trace_contexts, 1);
    o->rules =
        ta_arena_alloc(arena, sizeof(ta_trace_rule_compiled) * config->trace_rules, TA_ALIGN_MAX);
    o->chart_points = ta_arena_alloc(arena, config->trace_rules ? view->chart_count : 0, 1);
}

ta_status ta_system_layout(const ta_image *image, const ta_system_config *config, size_t *bytes) {
    const ta_image_view *view = ta_image_view_of(image);
    if (!view->base) return TA_ERROR_INVALID;
    ta_system_config normalized;
    ta_system_config_normalize(view, config, &normalized);
    ta_arena arena;
    carved o;
    ta_arena_init_measure(&arena);
    carve(&arena, view, &normalized, &o);
    *bytes = ta_arena_required(&arena);
    return TA_OK;
}

/* ---- binding host pointers ------------------------------------------------------------- */

static uint64_t serial_of(void *sysp, uint32_t actor) {
    ta_system *system = (ta_system *)sysp;
    uint32_t index = ta_system_resolve_actor(system, actor);
    return index == TA_NIL ? 0 : ta_actor_at(system, index)->serial;
}

static uint32_t name_of(void *sysp, uint32_t actor) {
    ta_system *system = (ta_system *)sysp;
    uint32_t index = ta_system_resolve_actor(system, actor);
    return index == TA_NIL ? TA_NIL : ta_actor_at(system, index)->name;
}

static void rebind(ta_system *system, const ta_image *image) {
    ta_core *core = &system->core;
    core->image_view = *ta_image_view_of(image);
    core->image = image;
    core->events = &system->events;
    core->timers = &system->timers;
    core->requests = &system->requests;
    core->workspaces = &system->workspaces;
    core->slab = &system->slab;
    core->datamodels = system->datamodels;
    core->datamodel_count = system->datamodel_count;
    core->chart_stats = SYSTEM_POINTER(system, chart_stats_relative, ta_chart_stats);
    core->chart_datamodel = SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t);
    core->chart_context = SYSTEM_POINTER(system, chart_contexts_relative, void *);
    core->io_processors = system->config.io_processors;
    core->io_processor_count = system->config.io_processor_count;
    core->base = system->config.base;
    core->serial_of = serial_of;
    core->name_of = name_of;
    core->done_event = ta_system_done_event;
    core->system = system;
    uint32_t r = system->config.max_events / 8;
    core->reserve = r > 4 ? 4 : r;
    core->overrun_max = system->config.quantum / 2 + 16;
    int tracing = system->config.tracing == TA_TRACING_ENABLED;
    core->journal = tracing ? &system->journal : (ta_journal *)0;
    core->contexts = tracing ? &system->contexts : (ta_pool *)0;
    core->trace_clock = system->fuel_clock;
    core->trace_now = system->now;
    core->wall_ns = system->wall_ns;
    core->ticks_per_second = system->config.ticks_per_second;
    ta_system_trace_policy_apply(system);
}

static int string_equal_c_string(ta_string_view a, const char *b) {
    uint32_t n = 0;
    while (b[n])
        n++;
    return a.length == n && (n == 0 || ta_memcmp(a.pointer, b, n) == 0);
}

/* The text of a refusal, into the buffer the caller lent (NULL: none): what
 * does not fit is counted, so a length past the capacity says how much it
 * needed. */
static void refusal_write(ta_output *output, ta_string_view text) {
    ta_output_write(output, text.pointer, text.length);
}

static ta_string_view refusal_text(const char *text) {
    uint32_t length = 0;
    while (text[length])
        length++;
    return (ta_string_view){text, length};
}

/* chart `order` declares datamodel `node`, which this host does not
 * register (it registers `ecmascript`) */
static void datamodel_refusal(ta_system *system, const ta_system_setup *setup, uint32_t chart) {
    if (!setup->error) return;
    ta_output output = ta_output_over(*setup->error, (const ta_allocator *)0);
    refusal_write(&output, refusal_text("chart `"));
    refusal_write(&output, ta_image_chart_name(setup->image, chart));
    refusal_write(&output, refusal_text("` declares datamodel `"));
    refusal_write(&output, ta_image_chart_datamodel(setup->image, chart));
    refusal_write(&output, refusal_text("`, which this host does not register (it registers "));
    for (uint32_t i = 0; i < setup->datamodel_count; i++) {
        if (i) refusal_write(&output, refusal_text(i + 1 == setup->datamodel_count ? " and " : ", "));
        refusal_write(&output, refusal_text("`"));
        refusal_write(&output, refusal_text(system->datamodels[i].vtable->name));
        refusal_write(&output, refusal_text("`"));
    }
    if (!setup->datamodel_count) refusal_write(&output, refusal_text("none"));
    refusal_write(&output, refusal_text(")"));
    setup->error->length = output.length;
}

/* Copy datamodel bindings (+ builtin null) and map charts to them. */
static ta_status bind_datamodels(ta_system *system, const ta_system_setup *setup) {
    const ta_datamodel_binding *datamodels = setup->datamodels;
    uint32_t n = setup->datamodel_count;
    if (n > TA_MAX_DATAMODELS) return TA_ERROR_INVALID;
    int have_null = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (!datamodels[i].vtable || !datamodels[i].vtable->name) return TA_ERROR_INVALID;
        system->datamodels[i] = datamodels[i];
        const char *nm = datamodels[i].vtable->name;
        if (nm[0] == 'n' && nm[1] == 'u' && nm[2] == 'l' && nm[3] == 'l' && nm[4] == 0)
            have_null = 1;
    }
    system->datamodel_count = n;
    if (!have_null) {
        system->datamodels[n].vtable = ta_datamodel_null();
        system->datamodels[n].datamodel = (void *)0;
        system->datamodel_count = n + 1;
    }
    uint8_t *cdm = SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t);
    for (uint32_t c = 0; c < system->chart_count; c++) {
        ta_string_view want = ta_image_chart_datamodel(setup->image, c);
        uint32_t k = 0;
        while (k < system->datamodel_count &&
               !string_equal_c_string(want, system->datamodels[k].vtable->name))
            k++;
        if (k == system->datamodel_count) {
            datamodel_refusal(system, setup, c);
            return TA_ERROR_UNSUPPORTED;
        }
        cdm[c] = (uint8_t)k;
    }
    return TA_OK;
}

/* A datamodel that refuses a chart writes why into setup->error. */
static ta_status attach_charts(ta_system *system, const ta_system_setup *setup) {
    const ta_image *image = setup->image;
    void **context = SYSTEM_POINTER(system, chart_contexts_relative, void *);
    uint8_t *cdm = SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t);
    const ta_image_view *view = ta_image_view_of(image);
    for (uint32_t c = 0; c < system->chart_count; c++) {
        const ta_datamodel_binding *binding = &system->datamodels[cdm[c]];
        context[c] = (void *)0;
        if (binding->vtable->chart_attach) {
            ta_datamodel_chart chart = {sizeof chart, c, image, view->charts[c].binding,
                                        (uint32_t)(system->config.first_serial >> 32),
                                        setup->error};
            ta_status status =
                binding->vtable->chart_attach(binding->datamodel, &chart, &context[c]);
            if (status != TA_OK) return status;
        }
    }
    return TA_OK;
}

static void detach_charts(ta_system *system) {
    void **context = SYSTEM_POINTER(system, chart_contexts_relative, void *);
    uint8_t *cdm = SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t);
    for (uint32_t c = 0; c < system->chart_count; c++) {
        const ta_datamodel_binding *binding = &system->datamodels[cdm[c]];
        if (binding->vtable->chart_detach)
            binding->vtable->chart_detach(binding->datamodel, context[c]);
        context[c] = (void *)0;
    }
}

/* ---- init ------------------------------------------------------------------------------ */

static ta_system *place(void *memory, size_t length, const ta_image_view *view,
                        const ta_system_config *config, carved *o, ta_arena *arena) {
    if (memory)
        ta_memset(memory, 0, length); /* dead storage starts zero: snapshots carry no residue */
    ta_arena_init(arena, memory, length);
    carve(arena, view, config, o);
    if (arena->failed) return (ta_system *)0;
    return (ta_system *)ta_arena_pointer(arena, o->header);
}

static void set_rels(ta_system *system, ta_arena *arena, const carved *o) {
    system->effects_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->effects) - (intptr_t)system);
    system->effect_views_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->effect_views) - (intptr_t)system);
    system->sessions_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->sessions) - (intptr_t)system);
    system->chart_datamodels_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->chart_datamodels) - (intptr_t)system);
    system->chart_contexts_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->chart_contexts) - (intptr_t)system);
    system->chart_stats_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->chart_stats) - (intptr_t)system);
    system->rules_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->rules) - (intptr_t)system);
    system->chart_points_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->chart_points) - (intptr_t)system);
    system->actor_links_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->actor_links) - (intptr_t)system);
    system->names_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->names) - (intptr_t)system);
    system->invocations_relative =
        (int64_t)((intptr_t)ta_arena_pointer(arena, o->invocations) - (intptr_t)system);
    system->session_capacity = o->session_capacity;
    system->name_capacity = o->name_capacity;
    system->invocation_capacity = o->invocation_capacity;
}

ta_status ta_system_init(const ta_system_setup *setup, ta_system **out) {
    void *memory = setup->memory.pointer;
    size_t length = setup->memory.length;
    const ta_image *image = setup->image;
    const ta_system_config *config = setup->config;
    const ta_image_view *view = ta_image_view_of(image);
    *out = (ta_system *)0;
    if (!memory || !view->base) return TA_ERROR_INVALID;
    ta_system_config normalized;
    ta_system_config_normalize(view, config, &normalized);
    if (normalized.last_serial <= normalized.first_serial) return TA_ERROR_INVALID; /* no ids */
    /* The layout id, from its description written where the region will be
     * (place() zeroes it next): the region is larger than the description. */
    uint64_t layout_id = 0;
    ta_buffer scratch = {memory, length, 0};
    if (ta_system_layout_description(&scratch, &layout_id) != TA_OK) return TA_ERROR_NO_MEMORY;
    ta_arena arena;
    carved o;
    ta_system *system = place(memory, length, view, &normalized, &o, &arena);
    if (!system) return TA_ERROR_NO_MEMORY;
    ta_memset(system, 0, sizeof *system);
    system->magic = TA_SYSTEM_MAGIC;
    system->layout_id = layout_id;
    system->region_size = arena.offset;
    system->config = normalized;
    ta_trace_policy_default(&system->policy);
    if (normalized.trace_policy) /* copied: the pointer is the caller's */
        ta_memcpy(&system->policy, normalized.trace_policy,
                  normalized.trace_policy->size &&
                          normalized.trace_policy->size < sizeof system->policy
                      ? normalized.trace_policy->size
                      : sizeof system->policy);
    system->policy.size = sizeof system->policy;
    system->config.trace_policy = (const ta_trace_policy *)0;
    ta_trace_policy given = system->policy;
    system->policy.rules = (const ta_trace_rule *)0; /* compiled below, once the slab is there */
    system->policy.rule_count = 0;
    system->chart_count = view->chart_count;
    system->next_serial = normalized.first_serial;
    system->next_invocation = normalized.first_serial;
    ta_pool_init(&system->actors, ta_arena_pointer(&arena, o.actor_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.actor_generations), sizeof(ta_actor),
                 normalized.max_actors);
    ta_pool_init(&system->events, ta_arena_pointer(&arena, o.event_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.event_generations), sizeof(ta_event),
                 normalized.max_events);
    ta_pool_init(&system->timers, ta_arena_pointer(&arena, o.timer_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.timer_generations), sizeof(ta_timer),
                 normalized.max_timers);
    ta_heap_init(&system->heap, (ta_heap_node *)ta_arena_pointer(&arena, o.heap_nodes),
                 (uint32_t *)ta_arena_pointer(&arena, o.heap_positions), normalized.max_timers);
    ta_pool_init(&system->workspaces, ta_arena_pointer(&arena, o.workspace_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.workspace_generations),
                 o.workspace_size, normalized.workspaces);
    ta_pool_init(&system->requests, ta_arena_pointer(&arena, o.request_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.request_generations),
                 sizeof(ta_request), normalized.max_requests);
    ta_slab_init(&system->slab, ta_arena_pointer(&arena, o.slab_pages),
                 (ta_slab_page *)ta_arena_pointer(&arena, o.slab_metadata), o.page_count);
    ta_index_queue_init(&system->run_queue);
    ta_index_queue_init(&system->workspace_queue);
    ta_index_queue_init(&system->wake_queue);
    ta_index_queue_init(&system->pending_spawns);
    set_rels(system, &arena, &o);
    ta_journal_init(&system->journal, ta_arena_pointer(&arena, o.trace_storage),
                    normalized.trace_bytes);
    /* acknowledged records stay as history, so a snapshot shows recent traces */
    ta_journal_retain(&system->journal, (uint32_t)offsetof(ta_trace_record, size));
    ta_pool_init(&system->contexts, ta_arena_pointer(&arena, o.context_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.context_generations),
                 sizeof(ta_trace_entry), normalized.trace_contexts);
    ta_trace_generator_seed(&system->generator, normalized.trace_seed);
    system->effects_capacity = normalized.outbox;
    uint32_t *session = SYSTEM_POINTER(system, sessions_relative, uint32_t);
    for (uint32_t i = 0; i < system->session_capacity; i++)
        session[i] = TA_NIL;
    uint32_t *names = SYSTEM_POINTER(system, names_relative, uint32_t);
    for (uint32_t i = 0; i < system->name_capacity; i++)
        names[i] = TA_NIL;
    uint32_t *invocations = SYSTEM_POINTER(system, invocations_relative, uint32_t);
    for (uint32_t i = 0; i < system->invocation_capacity; i++)
        invocations[i] = TA_NIL;
    ta_status status = bind_datamodels(system, setup);
    if (status != TA_OK) return status;
    rebind(system, image);
    status = attach_charts(system, setup);
    if (status != TA_OK) return status;
    if (normalized.tracing == TA_TRACING_ENABLED) {
        status = ta_system_trace_rules_set(system, &given);
        if (status != TA_OK) return status;
    }
    system->core.out.target = system->core.out.source = system->core.out.type =
        system->core.out.sendid = TA_NIL;
    system->core.out.label = TA_NIL;
    *out = system;
    return TA_OK;
}

/* ---- sessions ---------------------------------------------------------------------------- */

/* Linear probing over session_capacity >= 2 * max_actors; a removal closes
 * the gap by shifting later entries in its cluster back, leaving no
 * tombstones so lookup and serial_next stay O(1) expected under churn. */

static uint32_t session_hash(uint64_t serial, uint32_t capacity) {
    uint64_t h = serial * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(h >> 32) & (capacity - 1u);
}

void ta_system_session_insert(ta_system *system, uint32_t index) {
    uint32_t *t = SYSTEM_POINTER(system, sessions_relative, uint32_t);
    uint32_t mask = system->session_capacity - 1u;
    uint32_t i = session_hash(ta_actor_at(system, index)->serial, system->session_capacity);
    while (t[i] != TA_NIL)
        i = (i + 1u) & mask;
    t[i] = index;
    system->session_count++;
}

uint32_t ta_system_session_lookup(const ta_system *system, uint64_t serial) {
    const uint32_t *t = SYSTEM_POINTER(system, sessions_relative, uint32_t);
    uint32_t mask = system->session_capacity - 1u;
    uint32_t i = session_hash(serial, system->session_capacity);
    for (uint32_t n = 0; n < system->session_capacity && t[i] != TA_NIL; n++, i = (i + 1u) & mask)
        if (ta_pool_live(&system->actors, t[i]) && ta_actor_at(system, t[i])->serial == serial)
            return t[i];
    return TA_NIL;
}

static void session_remove(ta_system *system, uint32_t index) {
    uint32_t *t = SYSTEM_POINTER(system, sessions_relative, uint32_t);
    uint32_t mask = system->session_capacity - 1u;
    uint32_t i = session_hash(ta_actor_at(system, index)->serial, system->session_capacity);
    for (uint32_t n = 0; n < system->session_capacity && t[i] != TA_NIL && t[i] != index; n++)
        i = (i + 1u) & mask;
    if (t[i] != index) return;
    /* close the gap: an entry after it moves back when its home is not
     * strictly between the gap and its slot */
    for (uint32_t j = (i + 1u) & mask; t[j] != TA_NIL; j = (j + 1u) & mask) {
        uint32_t home = session_hash(ta_actor_at(system, t[j])->serial, system->session_capacity);
        if (((j - home) & mask) >= ((j - i) & mask)) {
            t[i] = t[j];
            i = j;
        }
    }
    t[i] = TA_NIL;
    system->session_count--;
}

/* ---- the index of external invocations ------------------------------------------------------ */

/* Each running external invocation has one slot, which holds its request's
 * index; its id is in the request. Linear probing, and a removal moves the
 * entries after it back into the gap, so no slot is left marked deleted
 * (invocations come and go far more often than sessions): an insertion, a
 * lookup and a removal cost O(1) expected, at a load of at most 1/2. */

static uint32_t *invocation_slots(const ta_system *system) {
    return SYSTEM_POINTER(system, invocations_relative, uint32_t);
}

static uint32_t invocation_id_hash(uint64_t invocation, uint32_t capacity) {
    uint64_t h = invocation * 0x9E3779B97F4A7C15ull;
    return (uint32_t)(h >> 32) & (capacity - 1);
}

static uint64_t invocation_at(const ta_system *system, uint32_t ri) {
    return ((const ta_request *)ta_pool_at(&system->requests, ri))->invocation;
}

void ta_system_invocation_insert(ta_system *system, uint32_t ri) {
    uint32_t *slots = invocation_slots(system), mask = system->invocation_capacity - 1;
    uint32_t i = invocation_id_hash(invocation_at(system, ri), system->invocation_capacity);
    while (slots[i] != TA_NIL)
        i = (i + 1) & mask;
    slots[i] = ri;
    system->invocation_count++;
}

uint32_t ta_system_invocation_lookup(const ta_system *system, uint64_t invocation) {
    const uint32_t *slots = invocation_slots(system);
    uint32_t mask = system->invocation_capacity - 1;
    uint32_t i = invocation_id_hash(invocation, system->invocation_capacity);
    for (uint32_t n = 0; n < system->invocation_capacity && slots[i] != TA_NIL; n++, i = (i + 1) & mask)
        if (invocation_at(system, slots[i]) == invocation) return slots[i];
    return TA_NIL;
}

void ta_system_invocation_remove(ta_system *system, uint32_t ri) {
    uint32_t *slots = invocation_slots(system), mask = system->invocation_capacity - 1;
    uint32_t i = invocation_id_hash(invocation_at(system, ri), system->invocation_capacity);
    for (uint32_t n = 0; n < system->invocation_capacity && slots[i] != ri && slots[i] != TA_NIL; n++)
        i = (i + 1) & mask;
    if (slots[i] != ri) return;
    /* close the gap: an entry after it moves back when its home is not
     * strictly between the gap and its slot */
    for (uint32_t j = (i + 1) & mask; slots[j] != TA_NIL; j = (j + 1) & mask) {
        uint32_t home = invocation_id_hash(invocation_at(system, slots[j]), system->invocation_capacity);
        int between = i <= j ? (i < home && home <= j) : (i < home || home <= j);
        if (between) continue;
        slots[i] = slots[j];
        i = j;
    }
    slots[i] = TA_NIL;
    system->invocation_count--;
}

/* ---- the index of names ------------------------------------------------------------------- */

/* Each distinct name of a live actor has one slot, which holds the oldest
 * actor of that name; the others follow it in a ring (actor_links), in the
 * order they came. A lookup, an insertion and a removal cost O(1) expected:
 * a hash of the name and a few probes, whatever the population. */

static ta_actor_links *names_links(const ta_system *system) {
    return SYSTEM_POINTER(system, actor_links_relative, ta_actor_links);
}

static uint32_t names_hash(ta_string_view name, uint32_t capacity) {
    uint32_t h = 2166136261u; /* FNV-1a */
    for (uint32_t i = 0; i < name.length; i++)
        h = (h ^ (unsigned char)name.pointer[i]) * 16777619u;
    return (h ^ (h >> 16)) & (capacity - 1);
}

static ta_string_view names_actor_name(const ta_system *system, uint32_t index) {
    return ta_shared_string_get(&system->core, ta_actor_at(system, index)->name);
}

static int names_equal(ta_string_view a, ta_string_view b) {
    return a.length == b.length && (!a.length || ta_memcmp(a.pointer, b.pointer, a.length) == 0);
}

/* The slot of `name`, or the empty slot where it would go. */
static uint32_t names_slot(const ta_system *system, ta_string_view name) {
    const uint32_t *t = SYSTEM_POINTER(system, names_relative, uint32_t);
    uint32_t mask = system->name_capacity - 1, i = names_hash(name, system->name_capacity);
    while (t[i] != TA_NIL && !names_equal(names_actor_name(system, t[i]), name))
        i = (i + 1) & mask;
    return i;
}

void ta_system_name_insert(ta_system *system, uint32_t index) {
    uint32_t *t = SYSTEM_POINTER(system, names_relative, uint32_t);
    ta_actor_links *links = names_links(system);
    uint32_t i = names_slot(system, names_actor_name(system, index));
    links[index].requests = 0;
    if (t[i] == TA_NIL) {
        t[i] = index;
        links[index].name_prev = links[index].name_next = index;
        system->name_count++;
        return;
    }
    uint32_t head = t[i], tail = links[head].name_prev; /* the newest goes last */
    links[index].name_prev = tail;
    links[index].name_next = head;
    links[tail].name_next = index;
    links[head].name_prev = index;
}

static void names_remove(ta_system *system, uint32_t index) {
    uint32_t *t = SYSTEM_POINTER(system, names_relative, uint32_t);
    ta_actor_links *links = names_links(system);
    uint32_t mask = system->name_capacity - 1;
    uint32_t i = names_slot(system, names_actor_name(system, index));
    TA_ASSERT(t[i] != TA_NIL);
    uint32_t prev = links[index].name_prev, next = links[index].name_next;
    links[index].name_prev = links[index].name_next = TA_NIL;
    if (next != index) { /* others keep the name: unlink, the next oldest heads it */
        links[prev].name_next = next;
        links[next].name_prev = prev;
        if (t[i] == index) t[i] = next;
        return;
    }
    /* the last of its name: empty the slot, and move back each later one of
     * its cluster whose probe would no longer reach it */
    system->name_count--;
    for (uint32_t j = (i + 1) & mask; t[j] != TA_NIL; j = (j + 1) & mask) {
        uint32_t home = names_hash(names_actor_name(system, t[j]), system->name_capacity);
        if (((j - home) & mask) >= ((j - i) & mask)) {
            t[i] = t[j];
            i = j;
        }
    }
    t[i] = TA_NIL;
}

/* ---- requests ------------------------------------------------------------------------------ */

uint32_t ta_system_request_alloc(ta_system *system, uint32_t index) {
    uint32_t ri = ta_pool_alloc(&system->requests);
    if (ri == TA_NIL) return TA_NIL;
    ta_request *request = (ta_request *)ta_pool_at(&system->requests, ri);
    ta_memset(request, 0, sizeof *request);
    request->actor = ta_pool_handle(&system->actors, index);
    names_links(system)[index].requests++;
    return ri;
}

void ta_system_request_free(ta_system *system, uint32_t ri) {
    uint32_t index =
        ta_system_resolve_actor(system, ((ta_request *)ta_pool_at(&system->requests, ri))->actor);
    if (index != TA_NIL) names_links(system)[index].requests--; /* else: it ended, and its count */
    ta_pool_free(&system->requests, ri);
}

uint32_t ta_system_actor_requests(const ta_system *system, uint32_t index) {
    return names_links(system)[index].requests;
}

ta_actor_links *ta_system_actor_links(const ta_system *system) {
    return names_links(system);
}

/* ---- actors -------------------------------------------------------------------------------- */

uint32_t ta_system_resolve_actor(const ta_system *system, uint32_t handle) {
    if (handle & TA_EXTERNAL_INVOKE_BIT) return TA_NIL;
    return ta_pool_resolve(&system->actors, handle);
}

void ta_system_make_runnable(ta_system *system, uint32_t index) {
    ta_actor *actor = ta_actor_at(system, index);
    if (actor->state == TA_ACTOR_HIBERNATED) {
        ta_system_wake_request(system, index);
    } else if (actor->state == TA_ACTOR_IDLE) {
        actor->state = TA_ACTOR_RUNNABLE;
        ta_index_queue_push(&system->run_queue, &system->actors, 0, index);
        system->runnable_count++;
    }
}

void ta_system_mailbox_push(ta_system *system, uint32_t index, uint32_t event_index) {
    ta_actor *actor = ta_actor_at(system, index);
    system->stats_delivered++;
    ta_event *event = ta_event_at(&system->core, event_index);
    event->next = TA_NIL;
    if (actor->mailbox_tail == TA_NIL)
        actor->mailbox_head = event_index;
    else
        ta_event_at(&system->core, actor->mailbox_tail)->next = event_index;
    actor->mailbox_tail = event_index;
    actor->mailbox_length++;
    ta_system_make_runnable(system, index);
}

void ta_system_actor_variables(ta_system *system, const ta_actor *actor,
                               ta_system_variables_buffer *buffer,
                               ta_datamodel_system_variables *variables) {
    uint32_t sl = ta_format_u64(buffer->session_id, actor->serial);
    uint32_t ll = 0;
    if (system->config.base.length < sizeof buffer->location - 40) { /* the address base */
        ll = system->config.base.length;
        ta_memcpy(buffer->location, system->config.base.pointer, ll);
    }
    ta_memcpy(buffer->location + ll, "#_scxml_", 8);
    ll += 8;
    ll += ta_format_u64(buffer->location + ll, actor->serial);
    uint32_t nio = 1;
    buffer->io_processors[0].type.pointer = TA_SCXML_IO_PROCESSOR;
    buffer->io_processors[0].type.length = (uint32_t)sizeof TA_SCXML_IO_PROCESSOR - 1;
    buffer->io_processors[0].location.pointer = buffer->location;
    buffer->io_processors[0].location.length = ll;
    for (uint32_t i = 0; i < system->config.io_processor_count && nio < 17; i++, nio++) {
        buffer->io_processors[nio].type = system->config.io_processors[i].type;
        buffer->io_processors[nio].location = system->config.io_processors[i].location;
    }
    variables->size = sizeof *variables;
    variables->io_processor_count = nio;
    variables->sessionid.pointer = buffer->session_id;
    variables->sessionid.length = sl;
    variables->name = ta_shared_string_get(&system->core, actor->name);
    variables->io_processors = buffer->io_processors;
}

/* The bootstrap's context: a root's starts a trace (or continues the host's
 * traceparent); an invoked child's is caused by its parent's current step.
 * Then the spawned record. */
static void trace_spawn(ta_system *system, uint32_t index, ta_instance *instance, uint32_t parent,
                        ta_string_view traceparent) {
    ta_core *core = &system->core;
    ta_trace_context value;
    uint32_t parent_index = parent ? ta_system_resolve_actor(system, parent) : TA_NIL;
    if (parent_index != TA_NIL) {
        ta_actor *parent_actor = ta_actor_at(system, parent_index);
        instance->trace = parent_actor->state == TA_ACTOR_HIBERNATED
                              ? TA_NIL
                              : ta_core_step_context(core, ta_actor_instance(system, parent_actor));
        value = ta_trace_context_value(core, instance->trace);
    } else {
        ta_trace_ask ask = {TA_TRACE_AT_START, TA_TRACE_FROM_SPAWN, index, instance->chart, TA_NIL};
        instance->trace = ta_system_start_trace(system, traceparent, 0, &ask, &value);
    }
    ta_actor *actor = ta_actor_at(system, index);
    ta_trace_record *record = ta_system_trace_lifecycle(
        system, index, TA_TRACE_SPAWNED, (uint32_t)(sizeof *record + sizeof(ta_trace_spawned)),
        &value, 0, TA_TRACE_STEP_SPAWNED);
    if (!record) return;
    ta_trace_spawned *spawned = (ta_trace_spawned *)ta_trace_record_body(record);
    spawned->name = actor->name;
    ta_shared_string_retain(core, actor->name);
    spawned->parent = parent;
    ta_trace_record_commit(core->journal, record);
}

/* The next session id: after the last one handed out, in the range
 * (first_serial, last_serial]; past its end they start again at its
 * beginning, skipping the sessions the system holds (a hibernated one keeps
 * its record, so it is skipped too). Once a session of the range was
 * exported, it may live on in another system with its id, which this one
 * cannot see: from then on only ids above any handed out before are given,
 * and past the end TA_ERROR_LIMIT. TA_ERROR_LIMIT too for a range every id of
 * which is held. Expected O(1) a call: the system holds far fewer sessions
 * than its range has ids, so a run of held ids is short. */
static ta_status serial_next(ta_system *system, uint64_t *out) {
    uint64_t first = system->config.first_serial, last = system->config.last_serial;
    uint64_t serial = system->next_serial;
    if (system->serials_exported && serial < system->serial_high) serial = system->serial_high;
    for (uint64_t looked = 0; looked < last - first; looked++) {
        if (serial >= last) {
            if (system->serials_exported) return TA_ERROR_LIMIT;
            serial = first;
        }
        serial++;
        if (ta_system_session_lookup(system, serial) == TA_NIL) {
            system->next_serial = serial;
            if (serial > system->serial_high) system->serial_high = serial;
            *out = serial;
            return TA_OK;
        }
    }
    return TA_ERROR_LIMIT;
}

uint32_t ta_system_spawn_actor(ta_system *system, uint32_t chart, ta_string_view name,
                               ta_payload params, uint32_t parent, uint32_t parent_slot,
                               ta_string_view traceparent, ta_status *status) {
    ta_core *core = &system->core;
    *status = TA_OK;
    if (chart >= system->chart_count || name.length > TA_SYSTEM_MAX_STRING) {
        *status = TA_ERROR_INVALID;
        return TA_NIL;
    }
    uint32_t index = ta_pool_alloc(&system->actors);
    if (index == TA_NIL) {
        *status = TA_ERROR_NO_MEMORY;
        return TA_NIL;
    }
    uint64_t serial = 0;
    *status = serial_next(system, &serial); /* the new slot is not in the session index yet */
    if (*status != TA_OK) {
        ta_pool_free(&system->actors, index);
        return TA_NIL;
    }
    ta_actor *actor = ta_actor_at(system, index);
    ta_memset(actor, 0, sizeof *actor);
    actor->next = TA_NIL;
    actor->mailbox_head = actor->mailbox_tail = actor->timers = TA_NIL;
    actor->parent = parent;
    actor->parent_slot = parent_slot;
    actor->serial = serial;
    actor->name = TA_NIL;
    actor->instance = ta_slab_alloc(&system->slab, ta_core_chart_instance_size(core, chart));
    ta_string_view cname =
        ta_image_view_string(&core->image_view, core->image_view.charts[chart].name);
    int same = name.length == cname.length &&
               (!name.length || ta_memcmp(name.pointer, cname.pointer, name.length) == 0);
    actor->name = (name.length && !same) ? ta_shared_string_new(core, name.pointer, name.length)
                                         : core->image_view.charts[chart].name;
    if (actor->instance == TA_NIL || actor->name == TA_NIL) {
        if (actor->instance != TA_NIL) ta_slab_free(&system->slab, actor->instance);
        ta_shared_string_release(core, actor->name);
        ta_pool_free(&system->actors, index);
        *status = TA_ERROR_NO_MEMORY;
        return TA_NIL;
    }
    /* system variables (copied by the datamodel during create) */
    ta_system_variables_buffer buffer;
    ta_datamodel_system_variables variables;
    ta_system_actor_variables(system, actor, &buffer, &variables);
    uint32_t handle = ta_pool_handle(&system->actors, index);
    ta_status ist = ta_core_instance_init(core, ta_actor_instance(system, actor), chart, handle,
                                          &variables, params);
    if (ist != TA_OK) {
        ta_slab_free(&system->slab, actor->instance);
        ta_shared_string_release(core, actor->name);
        ta_pool_free(&system->actors, index);
        *status = ist;
        return TA_NIL;
    }
    ta_system_session_insert(system, index);
    ta_system_name_insert(system, index);
    core->chart_stats[chart].actors++;
    core->chart_stats[chart].spawned++;
    system->stats_spawned++;
    trace_spawn(system, index, ta_actor_instance(system, actor), parent, traceparent);
    actor->state = TA_ACTOR_IDLE;
    actor->flags |= ACTOR_FLAG_TOUCHED;
    ta_system_make_runnable(system, index);
    return index;
}

static int unqueue(ta_system *system, ta_index_queue *queue, uint32_t index) {
    uint32_t prev = TA_NIL, cur = queue->head;
    while (cur != TA_NIL && cur != index) {
        prev = cur;
        cur = ta_actor_at(system, cur)->next;
    }
    if (cur == TA_NIL) return 0;
    uint32_t nxt = ta_actor_at(system, cur)->next;
    if (prev == TA_NIL)
        queue->head = nxt;
    else
        ta_actor_at(system, prev)->next = nxt;
    if (queue->tail == index) queue->tail = prev;
    return 1;
}

/* An invoked child that ends: its parent's slot stops naming it
 * (TA_INVOKE_CHILD_GONE). A parent that left the invoking state cleared the
 * slot itself, or put another child in it; a hibernated one keeps no children. */
static void forget_in_parent(ta_system *system, uint32_t index) {
    ta_actor *actor = ta_actor_at(system, index);
    uint32_t parent = ta_system_resolve_actor(system, actor->parent);
    if (parent == TA_NIL || ta_actor_at(system, parent)->state == TA_ACTOR_HIBERNATED) return;
    ta_instance *instance = ta_actor_instance(system, ta_actor_at(system, parent));
    if (ta_core_invoke_child(&system->core, instance, actor->parent_slot) ==
        ta_pool_handle(&system->actors, index))
        ta_core_set_invoke_child(&system->core, instance, actor->parent_slot, TA_INVOKE_CHILD_GONE);
}

void ta_system_reclaim(ta_system *system, uint32_t index, uint32_t how) {
    ta_core *core = &system->core;
    ta_actor *actor = ta_actor_at(system, index);
    if (how == RECLAIM_ENDED && actor->parent) forget_in_parent(system, index);
    ta_chart_stats *stats = &core->chart_stats[ta_actor_chart(system, actor)];
    stats->actors--;
    if (actor->state == TA_ACTOR_HIBERNATED) stats->hibernated--;
    if (how == RECLAIM_ENDED) {
        stats->ended++;
        /* destroyed: in the trace the session ended in, if it ended traced */
        ta_trace_context value;
        ta_memset(&value, 0, sizeof value);
        if (actor->state != TA_ACTOR_HIBERNATED)
            value = ta_trace_context_value(core, ta_actor_instance(system, actor)->trace);
        value.parent = 0;
        ta_trace_record *record =
            ta_system_trace_lifecycle(system, index, TA_TRACE_DESTROYED,
                                      (uint32_t)(sizeof *record + sizeof(ta_trace_lifecycle)),
                                      &value, 0, TA_TRACE_STEP_DESTROYED);
        if (record) {
            ta_trace_lifecycle *body = (ta_trace_lifecycle *)ta_trace_record_body(record);
            body->name = actor->name;
            ta_shared_string_retain(core, actor->name);
            ta_trace_record_commit(core->journal, record);
        }
    }
    if (actor->state == TA_ACTOR_RUNNABLE && unqueue(system, &system->run_queue, index))
        system->runnable_count--;
    if (actor->state == TA_ACTOR_WAIT_WORKSPACE) unqueue(system, &system->workspace_queue, index);
    int hibernated = actor->state == TA_ACTOR_HIBERNATED;
    if (hibernated) {
        if (actor->flags & ACTOR_FLAG_IN_WAKE_QUEUE) ta_system_wake_unlink(system, index);
        if (actor->flags & ACTOR_FLAG_WAKE_SENT) system->pending_wake_count--;
        system->hibernated_count--;
    }
    for (uint32_t event = actor->mailbox_head; event != TA_NIL;) {
        uint32_t nx = ta_event_at(core, event)->next;
        ta_event_release(core, event);
        event = nx;
    }
    actor->mailbox_head = actor->mailbox_tail = TA_NIL;
    actor->mailbox_length = 0;
    ta_system_cancel_timers(system, index);
    if (!hibernated) { /* a hibernated actor's state lives in the host's blob */
        ta_core_instance_deinit(core, ta_actor_instance(system, actor));
        ta_slab_free(&system->slab, actor->instance);
    }
    names_remove(system, index);
    ta_shared_string_release(core, actor->name);
    session_remove(system, index);
    actor->state = TA_ACTOR_FREE;
    ta_pool_free(&system->actors, index);
}

/* ---- public actor API --------------------------------------------------------------------- */

#define GUARD(s)                                                                                   \
    do {                                                                                           \
        if ((s)->in_call) return TA_ERROR_STATE;                                                   \
    } while (0)

ta_status ta_system_boot(ta_system *system) {
    GUARD(system);
    const ta_image_view *view = &system->core.image_view;
    for (uint32_t i = 0; i < view->actor_count; i++) {
        ta_status status;
        ta_system_spawn_actor(system, view->actors[i].chart,
                              ta_image_view_string(view, view->actors[i].name), 0, 0, TA_NIL,
                              (ta_string_view){(const char *)0, 0}, &status);
        if (status != TA_OK) return status;
    }
    return TA_OK;
}

/* spawn and terminate are taken during a run too (system.h): the paths of
 * an internal <invoke> and of a parent cancelling its child */
ta_status ta_system_spawn(ta_system *system, const ta_spawn *spawn, uint32_t *actor) {
    ta_status status;
    uint32_t index = ta_system_spawn_actor(system, spawn->chart, spawn->name, spawn->params, 0,
                                           TA_NIL, spawn->traceparent, &status);
    if (actor) *actor = index == TA_NIL ? 0 : ta_pool_handle(&system->actors, index);
    return status;
}

ta_status ta_system_set_next_serial(ta_system *system, uint64_t serial) {
    GUARD(system);
    if (serial < system->config.first_serial || serial > system->config.last_serial)
        return TA_ERROR_INVALID;
    system->next_serial = serial;
    if (serial > system->serial_high) system->serial_high = serial; /* ids up to it are spoken for */
    return TA_OK;
}

ta_status ta_system_terminate(ta_system *system, uint32_t actor) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return TA_ERROR_STALE;
    ta_actor *actor_record = ta_actor_at(system, index);
    actor_record->flags |=
        ACTOR_FLAG_CANCEL | ACTOR_FLAG_ORPHAN; /* exits at its next microstep boundary; no done.invoke */
    if (actor_record->state != TA_ACTOR_HIBERNATED) /* else: applied when it is woken */
        ta_core_cancel(&system->core, ta_actor_instance(system, actor_record));
    ta_system_make_runnable(system, index);
    return TA_OK;
}

void ta_system_stats_get(const ta_system *system, ta_system_stats *o) {
    ta_system_stats z;
    ta_memset(&z, 0, sizeof z);
    z.size = sizeof z;
    z.actors = system->actors.used;
    z.actors_capacity = system->actors.capacity;
    z.events = system->events.used;
    z.events_capacity = system->events.capacity;
    z.timers = system->timers.used;
    z.timers_capacity = system->timers.capacity;
    z.workspaces = system->workspaces.used;
    z.workspaces_capacity = system->workspaces.capacity;
    z.requests = system->requests.used;
    z.requests_capacity = system->requests.capacity;
    z.slab_pages = system->slab.used_pages;
    z.slab_pages_capacity = system->slab.page_count;
    z.slab_page_bytes = TA_SLAB_PAGE;
    z.outbox = system->effects_length - system->effects_head;
    z.outbox_capacity = system->effects_capacity;
    z.runnable = system->runnable_count;
    z.region_bytes = system->region_size;
    z.delivered = system->stats_delivered;
    z.fuel = system->stats_fuel;
    z.turns = system->stats_turns;
    z.timers_fired = system->stats_timers;
    z.spawned = system->stats_spawned;
    z.now = system->now;
    z.hibernated = system->hibernated_count;
    z.wakes_pending = system->pending_wake_count;
    z.hibernations = system->stats_hibernations;
    z.wakes = system->stats_wakes;
    z.trace_bytes = system->journal.used;
    z.trace_bytes_capacity = system->journal.capacity;
    z.trace_contexts = system->contexts.used;
    z.trace_contexts_capacity = system->contexts.capacity;
    z.trace_records = system->journal.written_total;
    z.trace_records_lost = system->journal.lost_total;
    z.trace_contexts_dropped = system->core.contexts_dropped;
    z.fuel_clock = system->fuel_clock;
    z.traces_started = system->stats_traces_started;
    z.traces_sampled = system->stats_traces_sampled;
    z.next_deadline = ta_system_next_deadline(system);
    /* a pool hands out its free list before a slot it never used, so the
     * first slot never used is the most it held at once */
    z.actors_high_water = system->actors.high_water_mark;
    z.events_high_water = system->events.high_water_mark;
    z.timers_high_water = system->timers.high_water_mark;
    z.workspaces_high_water = system->workspaces.high_water_mark;
    z.requests_high_water = system->requests.high_water_mark;
    z.slab_pages_high_water = system->slab.high_water_mark;
    z.ticks_per_second = system->config.ticks_per_second;
    z.wall_ns = system->wall_ns;
    z.dropped_errors = system->core.dropped_errors;
    uint32_t n = o->size && o->size < sizeof z ? o->size : (uint32_t)sizeof z;
    ta_memcpy(o, &z, n);
    o->size = n;
}

ta_status ta_system_chart_stats_get(const ta_system *system, uint32_t chart, ta_chart_stats *out) {
    if (chart >= system->chart_count) return TA_ERROR_INVALID;
    ta_chart_stats z = SYSTEM_POINTER(system, chart_stats_relative, const ta_chart_stats)[chart];
    z.size = sizeof z;
    z.chart = chart;
    z.name =
        ta_image_view_string(&system->core.image_view, system->core.image_view.charts[chart].name);
    uint32_t n = out->size && out->size < sizeof z ? out->size : (uint32_t)sizeof z;
    ta_memcpy(out, &z, n);
    out->size = n;
    return TA_OK;
}

uint32_t ta_system_actor_by_session(const ta_system *system, uint64_t sessionid) {
    uint32_t index = ta_system_session_lookup(system, sessionid);
    return index == TA_NIL ? 0 : ta_pool_handle(&system->actors, index);
}

uint32_t ta_system_actors(const ta_system *system, uint32_t *cursor, ta_uint32_array out) {
    uint32_t n = 0, i = *cursor;
    for (; i < system->actors.high_water_mark && n < out.capacity; i++)
        if (ta_pool_live(&system->actors, i)) out.pointer[n++] = ta_pool_handle(&system->actors, i);
    *cursor = i;
    return n;
}

uint32_t ta_system_actor_by_name(const ta_system *system, ta_string_view name) {
    if (name.length > TA_SYSTEM_MAX_STRING) return 0; /* no actor has such a name */
    uint32_t index = SYSTEM_POINTER(system, names_relative, const uint32_t)[names_slot(system, name)];
    return index == TA_NIL ? 0 : ta_pool_handle(&system->actors, index);
}

void ta_system_deinit(ta_system *system) {
    if (!system || system->magic != TA_SYSTEM_MAGIC) return;
    if (!system->datamodel_count) return; /* a system to read (ta_system_read): nothing to let go */
    /* nothing more is traced; what the journal holds is let go */
    system->core.trace_kinds = 0;
    ta_memset(system->core.class_kinds, 0, sizeof system->core.class_kinds);
    for (ta_trace_view view; ta_system_trace(system, &view);)
        ta_system_trace_ack(system, view.length);
    /* the queues die with the system: drop them first so reclaiming a runnable
     * actor does not unlink it from a (singly linked) queue — O(n) each */
    ta_index_queue_init(&system->run_queue);
    ta_index_queue_init(&system->workspace_queue);
    ta_index_queue_init(&system->wake_queue);
    ta_index_queue_init(&system->pending_spawns);
    system->runnable_count = 0;
    for (uint32_t i = 0; i < system->actors.high_water_mark; i++) {
        if (!ta_pool_live(&system->actors, i)) continue;
        ta_actor *actor = ta_actor_at(system, i);
        if (actor->state != TA_ACTOR_HIBERNATED) actor->state = TA_ACTOR_IDLE;
        actor->flags &= (uint8_t)~ACTOR_FLAG_IN_WAKE_QUEUE;
        ta_system_reclaim(system, i, RECLAIM_ENDED);
    }
    ta_effect_record *effect = SYSTEM_POINTER(system, effects_relative, ta_effect_record);
    for (uint32_t i = system->effects_head; i < system->effects_length; i++)
        ta_system_effect_release(system, &effect[i]);
    system->effects_head = system->effects_length = 0;
    for (uint32_t i = 0; i < system->requests.high_water_mark; i++) {
        if (!ta_pool_live(&system->requests, i)) continue;
        ta_request *request = (ta_request *)ta_pool_at(&system->requests, i);
        if (request->kind == REQUEST_EXTERNAL_INVOKE) {
            ta_system_external_free(system, i);
            continue;
        }
        ta_shared_string_release(&system->core, request->invokeid);
        if (request->kind != REQUEST_PENDING_SPAWN)
            ta_shared_string_release(&system->core, request->source);
        if (request->payload && request->pad < system->datamodel_count) {
            /* params of an unresolved invoke belong to the parent's datamodel */
            const ta_datamodel_binding *binding = &system->datamodels[request->pad];
            if (binding->vtable->release)
                binding->vtable->release(binding->datamodel, request->payload);
        }
        ta_system_request_free(system, i);
    }
    ta_core_release_out(&system->core);
    detach_charts(system);
    system->magic = 0;
}

/* ---- inspection ---------------------------------------------------------------------------- */

ta_status ta_actor_watch(ta_system *system, uint32_t actor, uint32_t on) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return TA_ERROR_STALE;
    ta_actor *actor_record = ta_actor_at(system, index);
    if (actor_record->state == TA_ACTOR_HIBERNATED) return TA_ERROR_STALE;
    if (on) actor_record->flags |= ACTOR_FLAG_WATCHED;
    else actor_record->flags &= (uint8_t)~ACTOR_FLAG_WATCHED;
    return TA_OK;
}

ta_status ta_actor_info_get(const ta_system *system, uint32_t actor, ta_actor_info *out) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return TA_ERROR_STALE;
    const ta_actor *actor_record = ta_actor_at(system, index);
    ta_actor_info r;
    ta_memset(&r, 0, sizeof r);
    r.state = actor_record->state;
    r.parent = actor_record->parent;
    r.mailbox_length = actor_record->mailbox_length;
    r.serial = actor_record->serial;
    if (actor_record->state == TA_ACTOR_HIBERNATED) {
        r.chart = actor_record->instance;
        r.current_event_name = TA_NIL;
    } else {
        const ta_instance *instance = ta_actor_instance(system, actor_record);
        r.chart = instance->chart;
        r.in_macrostep = instance->phase != PHASE_STABLE && instance->phase != PHASE_DONE;
        r.current_event_name = instance->current_event == TA_NIL
                                   ? TA_NIL
                                   : ta_event_at(&system->core, instance->current_event)->name_id;
        r.datamodel_instance = instance->datamodel;
        const ta_chart_record *chart = &system->core.image_view.charts[instance->chart];
        const uint32_t *kids =
            ta_instance_word((ta_instance *)instance, ta_instance_layout_of(chart).invoke_children);
        for (uint32_t i = 0; i < chart->invoke_count;
             i++) /* not children that vanished (faulted) */
            r.invocations += kids[i] && ((kids[i] & TA_EXTERNAL_INVOKE_BIT) ||
                                         ta_system_resolve_actor(system, kids[i]) != TA_NIL);
        for (uint32_t i = 0; i < chart->invoke_count; i++)
            r.services += (kids[i] & TA_EXTERNAL_INVOKE_BIT) != 0;
    }
    size_t n = out->size && out->size < sizeof r ? out->size : sizeof r; /* size-first */
    r.size = (uint32_t)n;
    ta_memcpy(out, &r, n);
    return TA_OK;
}

uint32_t ta_actor_config(const ta_system *system, uint32_t actor, ta_uint32_array states) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return 0;
    const ta_actor *actor_record = ta_actor_at(system, index);
    if (actor_record->state == TA_ACTOR_HIBERNATED) return 0; /* its configuration is in the blob */
    ta_instance *instance = ta_actor_instance(system, actor_record);
    uint32_t n = 0, ns = system->core.image_view.charts[instance->chart].state_count;
    for (uint32_t state = 1; state < ns; state++)
        if (ta_core_in_state(&system->core, instance, state)) {
            if (n < states.capacity) states.pointer[n] = state;
            n++;
        }
    return n;
}

/* ---- inspection: delayed sends and history ------------------------------------------------- */

uint32_t ta_system_actor_timers(const ta_system *system, uint32_t actor, ta_actor_timer_array timers) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return 0;
    const ta_core *core = &system->core;
    uint32_t count = 0, kept = 0;
    for (uint32_t ti = ta_actor_at(system, index)->timers; ti != TA_NIL;
         ti = ((const ta_timer *)ta_pool_at(&system->timers, ti))->owner_next) {
        const ta_heap_node *node = ta_heap_find(&system->heap, ti);
        if (!node) continue;
        count++;
        ta_heap_node at_node;
        uint32_t at = kept;
        for (; at > 0; at--) { /* from the latest kept: a later send stops at once */
            at_node.due = timers.pointer[at - 1].due;
            at_node.sequence = timers.pointer[at - 1].sequence;
            if (!ta_heap_before(node, &at_node)) break;
        }
        if (at >= timers.capacity) continue;
        uint32_t last = kept < timers.capacity ? kept : timers.capacity - 1;
        for (uint32_t j = last; j > at; j--)
            timers.pointer[j] = timers.pointer[j - 1];
        const ta_event *event = ta_event_at(core, ((const ta_timer *)ta_pool_at(&system->timers, ti))->event);
        ta_actor_timer *timer = &timers.pointer[at];
        timer->due = node->due;
        timer->sequence = node->sequence;
        timer->pad = 0;
        timer->event = ta_shared_string_get(core, event->name);
        timer->sendid = event->sendid == TA_NIL ? (ta_string_view){(const char *)0, 0}
                                                : ta_shared_string_get(core, event->sendid);
        if (kept < timers.capacity) kept++;
    }
    return count;
}

uint32_t ta_system_actor_mailbox(const ta_system *system, uint32_t actor, ta_actor_queued_array events) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return 0;
    const ta_core *core = &system->core;
    uint32_t count = 0;
    for (uint32_t event_index = ta_actor_at(system, index)->mailbox_head; event_index != TA_NIL;) {
        const ta_event *event = ta_event_at(core, event_index);
        if (count < events.capacity) {
            ta_actor_queued *queued = &events.pointer[count];
            queued->event = ta_shared_string_get(core, event->name);
            queued->sendid = event->sendid == TA_NIL ? (ta_string_view){(const char *)0, 0}
                                                     : ta_shared_string_get(core, event->sendid);
        }
        count++;
        event_index = event->next;
    }
    return count;
}

ta_string_view ta_system_actor_name(const ta_system *system, uint32_t actor) {
    uint32_t index = ta_system_resolve_actor(system, actor);
    if (index == TA_NIL) return (ta_string_view){(const char *)0, 0};
    return names_actor_name(system, index);
}

uint32_t ta_system_actor_history(const ta_system *system, ta_actor_state_ref ref, ta_uint32_array states) {
    uint32_t index = ta_system_resolve_actor(system, ref.actor);
    if (index == TA_NIL) return 0;
    const ta_actor *actor = ta_actor_at(system, index);
    if (actor->state == TA_ACTOR_HIBERNATED) return 0; /* its history is in the blob */
    ta_instance *instance = ta_actor_instance(system, actor);
    const ta_chart_record *chart = &system->core.image_view.charts[instance->chart];
    if (ref.state >= chart->state_count || !chart->history_word_count) return 0;
    const ta_state_record *records = ta_chart_states(&system->core.image_view, chart);
    const ta_state_record *history = &records[ref.state];
    if (history->kind < TA_STATE_HISTORY_SHALLOW) return 0;
    ta_instance_layout layout = ta_instance_layout_of(chart);
    if (!ta_bitset_test(ta_instance_word(instance, layout.history_recorded), ref.state)) return 0;
    /* bit b of the recording is state parent + 1 + b (core.c, record_history) */
    const ta_bitset_word *recorded = ta_instance_word(instance, layout.history + history->history_offset);
    uint32_t parent = history->parent, bits = records[parent].end - parent - 1, n = 0;
    if (n < states.capacity) states.pointer[n] = parent;
    n++;
    for (uint32_t state = parent + 1; state < records[parent].end; state++) {
        if (records[state].kind >= TA_STATE_HISTORY_SHALLOW) continue;
        /* a recorded state or one of its ancestors */
        uint32_t first = ta_bitset_next(recorded, bits, state - parent - 1);
        if (first == TA_NIL || first >= records[state].end - parent - 1) continue;
        if (n < states.capacity) states.pointer[n] = state;
        n++;
    }
    return n;
}

/* ---- exhaustion ------------------------------------------------------------------------------ */

uint32_t ta_system_exhausted(ta_system *system) {
    ta_pool *pools[4] = {&system->actors, &system->requests, &system->timers, &system->events};
    static const uint32_t names[4] = {TA_POOL_ACTORS, TA_POOL_REQUESTS, TA_POOL_TIMERS,
                                      TA_POOL_EVENTS};
    uint32_t found = TA_POOL_NONE;
    /* a pool that refused and still has less room than was asked of it (a
     * flag of a pool that has room again is stale: what refused then is
     * not what refused now); then the slab, whose free bytes do not say
     * whether an object fits */
    for (uint32_t i = 0; i < 4 && found == TA_POOL_NONE; i++)
        if (pools[i]->refused && ta_pool_free_count(pools[i]) < pools[i]->refused) found = names[i];
    if (found == TA_POOL_NONE && system->slab.refused) found = TA_POOL_SLAB;
    for (uint32_t i = 0; i < 4; i++)
        pools[i]->refused = 0;
    system->slab.refused = 0;
    return found;
}

/* ---- relocation ------------------------------------------------------------------------------ */

ta_status ta_system_relocate(ta_system **relocated, ta_memory memory,
                             const ta_system_config *new_config) {
    ta_system *system = *relocated;
    GUARD(system);
    void *new_memory = memory.pointer;
    size_t new_length = memory.length;
    const ta_image_view *view = &system->core.image_view;
    ta_system_config config, wanted;
    ta_system_config_normalize(view, new_config ? new_config : &system->config, &wanted);
    /* a system keeps tracing on or off for its life: events hold contexts */
    wanted.tracing = system->config.tracing;
    wanted.identity = system->config.identity; /* its blobs stay its own */
    ta_system_config_normalize(view, &wanted, &config);
    config.io_processors = system->config.io_processors;
    config.io_processor_count = system->config.io_processor_count;
    config.base = system->config.base;
    config.trace_policy = (const ta_trace_policy *)0; /* the system keeps its own */
    if (config.trace_contexts < system->contexts.high_water_mark ||
        config.trace_bytes < system->journal.used || config.trace_rules < system->rule_count)
        return TA_ERROR_INVALID;
    if (config.max_actors < system->actors.high_water_mark ||
        config.max_events < system->events.high_water_mark ||
        config.max_timers < system->config.max_timers ||
        config.workspaces < system->workspaces.high_water_mark ||
        config.max_requests < system->requests.high_water_mark ||
        config.outbox < system->effects_length - system->effects_head)
        return TA_ERROR_INVALID;
    ta_arena arena;
    carved o;
    ta_system *new_system = place(new_memory, new_length, view, &config, &o, &arena);
    if (!new_system) return TA_ERROR_NO_MEMORY;
    if (o.page_count < system->slab.high_water_mark) return TA_ERROR_INVALID;
    *new_system = *system; /* scalar state; pools/heap/arrays re-pointed below */
    new_system->region_size = arena.offset;
    new_system->config = config;
    ta_pool_copy(&new_system->actors, ta_arena_pointer(&arena, o.actor_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.actor_generations), config.max_actors,
                 &system->actors);
    ta_pool_copy(&new_system->events, ta_arena_pointer(&arena, o.event_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.event_generations), config.max_events,
                 &system->events);
    ta_pool_copy(&new_system->timers, ta_arena_pointer(&arena, o.timer_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.timer_generations), config.max_timers,
                 &system->timers);
    ta_heap_copy(&new_system->heap, (ta_heap_node *)ta_arena_pointer(&arena, o.heap_nodes),
                 (uint32_t *)ta_arena_pointer(&arena, o.heap_positions), config.max_timers,
                 &system->heap);
    ta_pool_copy(&new_system->workspaces, ta_arena_pointer(&arena, o.workspace_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.workspace_generations),
                 config.workspaces, &system->workspaces);
    ta_pool_copy(&new_system->requests, ta_arena_pointer(&arena, o.request_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.request_generations),
                 config.max_requests, &system->requests);
    ta_slab_copy(&new_system->slab, ta_arena_pointer(&arena, o.slab_pages),
                 (ta_slab_page *)ta_arena_pointer(&arena, o.slab_metadata), o.page_count,
                 &system->slab);
    set_rels(new_system, &arena, &o);
    ta_journal_copy(&new_system->journal, ta_arena_pointer(&arena, o.trace_storage),
                    config.trace_bytes, &system->journal);
    ta_pool_copy(&new_system->contexts, ta_arena_pointer(&arena, o.context_slots),
                 (unsigned char *)ta_arena_pointer(&arena, o.context_generations),
                 config.trace_contexts, &system->contexts);
    new_system->effects_capacity = config.outbox;
    ta_effect_record *old_effects = SYSTEM_POINTER(system, effects_relative, ta_effect_record),
                     *new_effects = SYSTEM_POINTER(new_system, effects_relative, ta_effect_record);
    new_system->effects_length = system->effects_length - system->effects_head;
    new_system->effects_head = 0;
    for (uint32_t i = 0; i < new_system->effects_length; i++)
        new_effects[i] = old_effects[system->effects_head + i];
    ta_memcpy(SYSTEM_POINTER(new_system, chart_datamodels_relative, uint8_t),
              SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t), system->chart_count);
    ta_memcpy(SYSTEM_POINTER(new_system, chart_contexts_relative, void *),
              SYSTEM_POINTER(system, chart_contexts_relative, void *),
              sizeof(void *) * system->chart_count);
    ta_memcpy(SYSTEM_POINTER(new_system, chart_stats_relative, ta_chart_stats),
              SYSTEM_POINTER(system, chart_stats_relative, ta_chart_stats),
              sizeof(ta_chart_stats) * system->chart_count);
    ta_memcpy(SYSTEM_POINTER(new_system, rules_relative, ta_trace_rule_compiled),
              SYSTEM_POINTER(system, rules_relative, ta_trace_rule_compiled),
              sizeof(ta_trace_rule_compiled) * system->rule_count);
    if (config.trace_rules)
        ta_memcpy(SYSTEM_POINTER(new_system, chart_points_relative, uint8_t),
                  SYSTEM_POINTER(system, chart_points_relative, uint8_t), system->chart_count);
    uint32_t *session = SYSTEM_POINTER(new_system, sessions_relative, uint32_t);
    for (uint32_t i = 0; i < new_system->session_capacity; i++)
        session[i] = TA_NIL;
    new_system->session_count = 0;
    /* the rings move as they are (actor indices stay); each name's oldest
     * actor takes its slot in the new index */
    ta_memcpy(names_links(new_system), names_links(system),
              sizeof(ta_actor_links) * (size_t)system->actors.high_water_mark);
    uint32_t *names = SYSTEM_POINTER(new_system, names_relative, uint32_t);
    for (uint32_t i = 0; i < new_system->name_capacity; i++)
        names[i] = TA_NIL;
    rebind(new_system, system->core.image);
    const uint32_t *old_names = SYSTEM_POINTER(system, names_relative, const uint32_t);
    for (uint32_t i = 0; i < system->name_capacity; i++)
        if (old_names[i] != TA_NIL)
            names[names_slot(new_system, names_actor_name(new_system, old_names[i]))] = old_names[i];
    for (uint32_t i = 0; i < new_system->actors.high_water_mark; i++)
        if (ta_pool_live(&new_system->actors, i)) ta_system_session_insert(new_system, i);
    uint32_t *invocations = invocation_slots(new_system);
    for (uint32_t i = 0; i < new_system->invocation_capacity; i++)
        invocations[i] = TA_NIL;
    new_system->invocation_count = 0;
    for (uint32_t i = 0; i < new_system->requests.high_water_mark; i++)
        if (ta_pool_live(&new_system->requests, i) &&
            ((const ta_request *)ta_pool_at(&new_system->requests, i))->kind == REQUEST_EXTERNAL_INVOKE)
            ta_system_invocation_insert(new_system, i);
    system->magic = 0; /* the old region is dead */
    *relocated = new_system;
    return TA_OK;
}

/* ---- snapshot / restore ------------------------------------------------------------------------
 */

ta_status ta_system_snapshot(const ta_system *system, ta_buffer *out) {
    if (system->in_call) return TA_ERROR_STATE;
    if (system->effects_length != system->effects_head)
        return TA_ERROR_STATE; /* drain effects first */
    out->length = (size_t)system->region_size;
    if (out->capacity < system->region_size) return TA_ERROR_NO_MEMORY;
    void *buffer = out->pointer;
    ta_memcpy(buffer, system, (size_t)system->region_size);
    /* Only real state goes into the blob. Everything rebind() recomputes from
     * the image, config and datamodel bindings is derived (host and
     * self-pointers included), the kernel's `out`/`scratch` are transient and
     * empty between calls, and the datamodel contexts are re-attached by the
     * restore. Only the image hash survives: the restore validates it. */
    ta_system *t = (ta_system *)buffer;
    ta_journal_clear_unused(&t->journal); /* storage holding no record kept is zeroed */
    ta_core *core = &t->core;
    uint64_t hash = core->image_view.hash;
    uint32_t dropped = core->dropped_errors, overrun = core->overrun;
    uint64_t contexts_dropped = core->contexts_dropped;
    ta_memset(core, 0, sizeof *core);
    core->image_view.hash = hash;
    core->dropped_errors = dropped;
    core->overrun = overrun;
    core->contexts_dropped = contexts_dropped;
    ta_memset(t->datamodels, 0, sizeof t->datamodels); /* host pointers; re-bound on restore */
    t->config.io_processors = (const ta_io_processor_entry *)0;
    t->config.base = (ta_string_view){0, 0};
    ta_memset((unsigned char *)buffer + t->chart_contexts_relative, 0,
              sizeof(void *) * t->chart_count);
    return TA_OK;
}

/* The region copied into the setup's memory after the checks a restore
 * makes: alignment, room, the magic, this build's layout and the image. */
static ta_status region_copy(const ta_system_region *input, ta_system **out) {
    const ta_system_setup *setup = input->setup;
    void *memory = setup->memory.pointer;
    size_t length = setup->memory.length;
    const void *snap = input->snapshot.pointer;
    size_t snap_length = input->snapshot.length;
    *out = (ta_system *)0;
    const ta_image_view *view = ta_image_view_of(setup->image);
    if (((uintptr_t)memory & (TA_ALIGN_MAX - 1)) || length < snap_length ||
        snap_length < sizeof(ta_system))
        return TA_ERROR_INVALID;
    const ta_system *old = (const ta_system *)snap;
    if (old->magic != TA_SYSTEM_MAGIC || old->region_size != snap_length) return TA_ERROR_INVALID;
    /* This build's layout id, from its description written into the memory
     * the snapshot is copied into next (at least the snapshot's length); a
     * batch of segments computes it once and passes it in. */
    uint64_t layout_id = 0;
    if (input->layout) {
        if (length < input->layout->description_length) return TA_ERROR_INVALID;
        layout_id = input->layout->id;
    } else {
        ta_buffer scratch = {memory, length, 0};
        if (ta_system_layout_description(&scratch, &layout_id) != TA_OK) return TA_ERROR_INVALID;
    }
    if (old->layout_id != layout_id) return TA_ERROR_INVALID; /* another layout (docs/durability.md) */
    if (old->core.image_view.hash != view->hash) return TA_ERROR_INVALID; /* different image */
    ta_memcpy(memory, snap, snap_length);
    ta_system *system = (ta_system *)memory;
    ta_memset(system->datamodels, 0, sizeof system->datamodels);
    const ta_system_config *host = setup->config;
    system->config.io_processors =
        host ? host->io_processors : (const ta_io_processor_entry *)0;
    system->config.io_processor_count = host ? host->io_processor_count : 0;
    system->config.base = host ? host->base : (ta_string_view){0, 0};
    *out = system;
    return TA_OK;
}

ta_status ta_system_restore_region(const ta_system_region *input, ta_system **out) {
    *out = (ta_system *)0;
    ta_system *system;
    ta_status status = region_copy(input, &system);
    if (status != TA_OK) return status;
    status = bind_datamodels(system, input->setup);
    if (status != TA_OK) return status;
    rebind(system, input->setup->image);
    status = attach_charts(system, input->setup);
    if (status != TA_OK) return status;
    *out = system;
    return TA_OK;
}

ta_status ta_system_restore(const ta_system_setup *setup, ta_bytes snapshot, ta_system **out) {
    ta_system_region input = {setup, snapshot, (const ta_system_layout_id *)0};
    return ta_system_restore_region(&input, out);
}

ta_status ta_system_read_region(const ta_system_region *input, ta_system **out) {
    *out = (ta_system *)0;
    const ta_system_setup *setup = input->setup;
    if (setup->datamodel_count) return TA_ERROR_INVALID;
    ta_system *system;
    ta_status status = region_copy(input, &system);
    if (status != TA_OK) return status;
    /* every chart's binding the null datamodel's, none attached, and the
     * count 0, which marks a system to read: ta_system_run refuses it,
     * ta_system_deinit leaves it, and a payload's datamodel is past the
     * count, so nothing calls a datamodel */
    system->datamodels[0].vtable = ta_datamodel_null();
    system->datamodels[0].datamodel = (void *)0;
    system->datamodel_count = 0;
    uint8_t *datamodel_of = SYSTEM_POINTER(system, chart_datamodels_relative, uint8_t);
    void **context = SYSTEM_POINTER(system, chart_contexts_relative, void *);
    for (uint32_t c = 0; c < system->chart_count; c++) {
        datamodel_of[c] = 0;
        context[c] = (void *)0;
    }
    rebind(system, setup->image);
    *out = system;
    return TA_OK;
}

ta_status ta_system_read(const ta_system_setup *setup, ta_bytes region, ta_system **out) {
    ta_system_region input = {setup, region, (const ta_system_layout_id *)0};
    return ta_system_read_region(&input, out);
}
