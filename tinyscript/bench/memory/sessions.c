/* Bytes per SCXML session: Tinyscript's SCXML datamodel (datamodel/datamodel.c,
 * through its header, tests/scxml.c included for its compiler) against
 * tinyactors-core's QuickJS "ecmascript" datamodel, in the same system,
 * the same chart and the same harness.
 *
 *   sessions --engine tinyscript|quickjs --chart FILE --count N
 *            [--event NAME] [--field NAME=NUMBER ...] [--processor TYPE ...]
 *
 * One warm-up session is spawned and sent the event first, so the fixed
 * costs (the chart's compiled code, QuickJS's shared realm, the adapter's
 * per-chart buffers) are paid before the baseline. Then N sessions are
 * spawned and run until idle ("idle"), and each is sent one event and run
 * until idle again ("after one event"). Every count is a difference from
 * the baseline divided by N:
 *
 *   resident     RssAnon of /proc/self/status: the process's anonymous pages
 *   malloc       every malloc chunk (count.c): usable size plus 8 B header
 *   region       ta_system_layout at N + 1 sessions less at 1: core's
 *                region, the same on both engines
 *   engine       QuickJS: its heap and 16 B per block (its counting
 *                allocator); Tinyscript: each realm's workspace in use
 *                (invocation header, slots, the managed arena's bump
 *                pointer, the handle table), read from the runtime
 *   by entry     what each datamodel vtable entry added to the engine and
 *                to malloc, summed over the sessions: create (the session's
 *                scope or realm with its system variables), init_data
 *                (the <data> values), bind_event (_event), evaluations
 *
 * The last line is one CSV row for the report. */
#include <malloc.h>
#define main ta_memory_adapter_main
#include "../../tests/scxml.c"
#undef main
#include "tinyscript.h"
#include <tinyactors/datamodel_ecmascript.h>
#include "quickjs.h"
#include "count.h"

enum { MEMORY_TINYSCRIPT, MEMORY_QUICKJS };
enum { MEMORY_SPAWN, MEMORY_EVENT, MEMORY_PHASES };
enum {
    MEMORY_CREATE,
    MEMORY_INIT_DATA,
    MEMORY_BIND_EVENT,
    MEMORY_EVALUATE,
    MEMORY_CAPTURE,
    MEMORY_RELEASE,
    MEMORY_OTHER,
    MEMORY_ENTRIES
};
static const char *const memory_entry_names[MEMORY_ENTRIES] = {
    "create", "init_data", "bind_event", "evaluate", "capture", "release", "other"};
enum { MEMORY_MAX_FIELDS = 8, MEMORY_MAX_PROCESSORS = 8, MEMORY_BATCH = 4096, MEMORY_SCRATCH = 512 * 1024 };

typedef struct {
    int64_t engine, heap;
} memory_mark;

typedef struct {
    int engine;
    const ta_datamodel_vtable *inner;
    ta_datamodel_ecmascript *ecmascript;
    int phase, counting;
    int64_t engine_added[MEMORY_ENTRIES][MEMORY_PHASES];
    int64_t heap_added[MEMORY_ENTRIES][MEMORY_PHASES];
    int64_t workspace_reserved; /* Tinyscript: each realm's blocks from the allocator */
    uint64_t *instances;
    size_t instance_count, instance_capacity;
} memory_measure;

static memory_measure measured;

/* The adapter whose sessions are measured (Tinyscript only). */
static ta_tinyscript_datamodel *measured_adapter;

static struct ta_tinyscript_invocation *memory_realm(uint64_t instance) {
    return ta_tinyscript_datamodel_realm(measured_adapter, instance);
}

static int64_t memory_engine(uint64_t instance) {
    if (measured.engine == MEMORY_QUICKJS)
        return (int64_t)(ta_datamodel_ecmascript_heap_bytes(measured.ecmascript) +
                         2 * sizeof(size_t) * ta_datamodel_ecmascript_heap_blocks(measured.ecmascript));
    const struct ta_tinyscript_invocation *realm = instance ? memory_realm(instance) : NULL;
    return realm ? (int64_t)ta_memory_realm_bytes(realm) : 0;
}

static memory_mark memory_mark_now(uint64_t instance) {
    return (memory_mark){memory_engine(instance), (int64_t)ta_memory_heap_now().bytes};
}

static void memory_mark_add(int entry, memory_mark before, uint64_t instance) {
    if (!measured.counting) return;
    memory_mark after = memory_mark_now(instance);
    measured.engine_added[entry][measured.phase] += after.engine - before.engine;
    measured.heap_added[entry][measured.phase] += after.heap - before.heap;
}

/* ---- the measuring vtable: each entry of the engine's, between two marks ---- */

static ta_status memory_create(void *datamodel, const ta_datamodel_start *start, uint64_t *out) {
    memory_mark before = memory_mark_now(0);
    ta_memory_calls_watch(measured.counting);
    ta_status status = measured.inner->create(datamodel, start, out);
    ta_memory_calls_watch(0);
    if (status != TA_OK) return status;
    if (measured.engine == MEMORY_QUICKJS) memory_mark_add(MEMORY_CREATE, before, 0);
    else {
        memory_mark_add(MEMORY_CREATE, before, *out);
        if (measured.counting) {
            measured.workspace_reserved += (int64_t)ta_memory_realm_reserved(memory_realm(*out));
        }
    }
    if (measured.counting && measured.instance_count < measured.instance_capacity)
        measured.instances[measured.instance_count++] = *out;
    return status;
}

static void memory_destroy(const ta_datamodel_call *call) {
    memory_mark before = memory_mark_now(0);
    measured.inner->destroy(call);
    memory_mark_add(MEMORY_OTHER, before, 0);
}

static ta_status memory_init_data(const ta_datamodel_call *call, uint32_t data) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->init_data(call, data);
    memory_mark_add(MEMORY_INIT_DATA, before, call->instance);
    return status;
}

static ta_status memory_bind_event(const ta_datamodel_call *call, const ta_event_view *event) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->bind_event(call, event);
    memory_mark_add(MEMORY_BIND_EVENT, before, call->instance);
    return status;
}

static void memory_detach_event(const ta_datamodel_call *call) {
    memory_mark before = memory_mark_now(call->instance);
    measured.inner->detach_event(call);
    memory_mark_add(MEMORY_BIND_EVENT, before, call->instance);
}

static ta_status memory_eval_condition(const ta_datamodel_call *call, ta_expression e, int *out) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->eval_condition(call, e, out);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_eval_string(const ta_datamodel_call *call, ta_expression e,
                                    ta_string_view *out) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->eval_string(call, e, out);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_assign(const ta_datamodel_call *call, ta_expression location,
                               ta_expression value) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->assign(call, location, value);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_assign_string(const ta_datamodel_call *call, ta_expression location,
                                      ta_string_view value) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->assign_string(call, location, value);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_script(const ta_datamodel_call *call, ta_expression e) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->script(call, e);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_log(const ta_datamodel_call *call, ta_expression e, ta_string_view *out) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->log(call, e, out);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_foreach_begin(const ta_datamodel_call *call, ta_expression array,
                                      ta_datamodel_loop *loop) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->foreach_begin(call, array, loop);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static ta_status memory_foreach_item(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->foreach_item(call, loop);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
    return status;
}

static void memory_foreach_end(const ta_datamodel_call *call, const ta_datamodel_loop *loop) {
    memory_mark before = memory_mark_now(call->instance);
    measured.inner->foreach_end(call, loop);
    memory_mark_add(MEMORY_EVALUATE, before, call->instance);
}

static ta_status memory_capture(const ta_datamodel_call *call, const ta_datamodel_capture *spec,
                                ta_payload *out) {
    memory_mark before = memory_mark_now(call->instance);
    ta_status status = measured.inner->capture(call, spec, out);
    memory_mark_add(MEMORY_CAPTURE, before, call->instance);
    return status;
}

static void memory_release(void *datamodel, ta_payload payload) {
    memory_mark before = memory_mark_now(0);
    measured.inner->release(datamodel, payload);
    memory_mark_add(MEMORY_RELEASE, before, 0);
}

static ta_datamodel_vtable memory_vtable(const ta_datamodel_vtable *inner) {
    ta_datamodel_vtable wrapped = *inner;
    wrapped.create = memory_create;
    wrapped.destroy = memory_destroy;
    if (inner->init_data) wrapped.init_data = memory_init_data;
    if (inner->bind_event) wrapped.bind_event = memory_bind_event;
    if (inner->detach_event) wrapped.detach_event = memory_detach_event;
    if (inner->eval_condition) wrapped.eval_condition = memory_eval_condition;
    if (inner->eval_string) wrapped.eval_string = memory_eval_string;
    if (inner->assign) wrapped.assign = memory_assign;
    if (inner->assign_string) wrapped.assign_string = memory_assign_string;
    if (inner->script) wrapped.script = memory_script;
    if (inner->log) wrapped.log = memory_log;
    if (inner->foreach_begin) wrapped.foreach_begin = memory_foreach_begin;
    if (inner->foreach_item) wrapped.foreach_item = memory_foreach_item;
    if (inner->foreach_end) wrapped.foreach_end = memory_foreach_end;
    if (inner->capture) wrapped.capture = memory_capture;
    if (inner->release) wrapped.release = memory_release;
    return wrapped;
}

/* ---- the harness ---- */

typedef struct {
    int engine;
    const char *chart, *event;
    uint32_t count;
    const char *field_names[MEMORY_MAX_FIELDS];
    uint64_t field_values[MEMORY_MAX_FIELDS];
    uint32_t field_count;
    ta_io_processor_entry processors[MEMORY_MAX_PROCESSORS];
    uint32_t processor_count;
} memory_options;

typedef struct {
    ta_system *system;
    void *datamodel; /* the binding's context: the adapter's observation or QuickJS's datamodel */
    uint64_t ended;  /* DONE and ERROR effects: sessions that did not stay */
} memory_host;

typedef struct {
    int64_t resident, heap, engine;
} memory_sample;

static int64_t memory_resident(void) {
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    int64_t kilobytes = -1;
    while (f && fgets(line, sizeof line, f))
        if (!strncmp(line, "RssAnon:", 8)) kilobytes = strtoll(line + 8, NULL, 10);
    if (f) fclose(f);
    return kilobytes * 1024;
}

static int64_t memory_engine_total(void) {
    if (measured.engine == MEMORY_QUICKJS) return memory_engine(0);
    int64_t total = 0;
    for (size_t i = 0; i < measured.instance_count; ++i) total += memory_engine(measured.instances[i]);
    return total;
}

static memory_sample memory_sample_now(void) {
    return (memory_sample){memory_resident(), (int64_t)ta_memory_heap_now().bytes,
                           memory_engine_total()};
}

/* Every realm's blocks, summed, and glibc's free bytes (in its arenas and their top), at a moment. */
typedef struct { ta_memory_blocks blocks; int64_t free; } memory_blocks_sample;

static memory_blocks_sample memory_blocks_now(const memory_options *options) {
    memory_blocks_sample sample = {{0}, 0};
    struct mallinfo2 info = mallinfo2();
    sample.free = (int64_t)info.fordblks;
    if (options->engine != MEMORY_TINYSCRIPT) return sample;
    for (size_t i = 0; i < measured.instance_count; ++i) {
        ta_memory_blocks one = ta_memory_realm_blocks(memory_realm(measured.instances[i]));
        sample.blocks.record += one.record;
        sample.blocks.main += one.main;
        sample.blocks.live += one.live;
        sample.blocks.overflow += one.overflow;
    }
    return sample;
}

static int memory_settle(memory_host *host) {
    for (unsigned turn = 0; turn < 1000000; ++turn) {
        ta_run result = ta_system_run(host->system, 1u << 20);
        const ta_effect *effects;
        uint32_t n = ta_system_effects(host->system, &effects);
        for (uint32_t i = 0; i < n; ++i)
            if (effects[i].kind == TA_EFFECT_DONE || effects[i].kind == TA_EFFECT_ERROR) ++host->ended;
        if (n) ta_system_effects_ack(host->system, n);
        if (result.status == TA_RUN_IDLE && !n) return 1;
        if (result.status == TA_RUN_FAULT || result.status == TA_RUN_EXHAUSTED) {
            fprintf(stderr, "run stopped: status %u detail %u\n", result.status, result.detail);
            return 0;
        }
    }
    return 0;
}

/* The event's data, a map of the --field numbers, as the engine's payload. */
static ta_payload memory_payload(const memory_options *options, memory_host *host) {
    if (!options->field_count) return 0;
    uint8_t room[256];
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){room, sizeof room, 0}, NULL);
    ta_cbor_write_map(&writer, options->field_count);
    for (uint32_t i = 0; i < options->field_count; ++i) {
        ta_cbor_write_text(&writer, ta_string(options->field_names[i]));
        ta_cbor_write_uint(&writer, options->field_values[i]);
    }
    ta_bytes cbor;
    if (ta_cbor_writer_bytes(&writer, &cbor) != TA_OK) return 0;
    if (options->engine == MEMORY_QUICKJS) {
        ta_payload payload = 0;
        return ta_datamodel_ecmascript_payload_from_cbor(host->datamodel, cbor, &payload) == TA_OK
                   ? payload : 0;
    }
    ta_payload payload = 0;
    return measured.inner->from_wire(host->datamodel, cbor, &payload) == TA_OK ? payload : 0;
}

static int memory_send(const memory_options *options, memory_host *host, uint32_t actor) {
    ta_payload data = memory_payload(options, host);
    if (options->field_count && !data) return 0;
    ta_event_in event = {.size = sizeof event, .target = actor, .name = ta_string(options->event),
                         .data = data};
    ta_status status = ta_system_send(host->system, &event);
    if (status == TA_OK) return 1;
    fprintf(stderr, "send to actor %u: %s\n", actor, ta_status_name(status));
    measured.inner->release(host->datamodel, data);
    return 0;
}

static int memory_spawn(memory_host *host, uint32_t *actor) {
    ta_status status = ta_system_spawn(host->system, &(ta_spawn){.chart = 0}, actor);
    if (status != TA_OK) fprintf(stderr, "spawn: %s\n", ta_status_name(status));
    return status == TA_OK;
}

static int memory_parse(int argc, char **argv, memory_options *options) {
    for (int i = 1; i + 1 < argc; i += 2) {
        const char *flag = argv[i], *value = argv[i + 1];
        if (!strcmp(flag, "--engine")) {
            if (!strcmp(value, "tinyscript")) options->engine = MEMORY_TINYSCRIPT;
            else if (!strcmp(value, "quickjs")) options->engine = MEMORY_QUICKJS;
            else return 0;
        } else if (!strcmp(flag, "--chart")) options->chart = value;
        else if (!strcmp(flag, "--count")) options->count = (uint32_t)strtoul(value, NULL, 10);
        else if (!strcmp(flag, "--event")) options->event = value;
        else if (!strcmp(flag, "--field") && options->field_count < MEMORY_MAX_FIELDS) {
            const char *equals = strchr(value, '=');
            if (!equals) return 0;
            char *name = calloc(1, (size_t)(equals - value) + 1);
            if (!name) return 0;
            memcpy(name, value, (size_t)(equals - value));
            options->field_names[options->field_count] = name;
            options->field_values[options->field_count++] = strtoull(equals + 1, NULL, 10);
        } else if (!strcmp(flag, "--processor") && options->processor_count < MEMORY_MAX_PROCESSORS)
            options->processors[options->processor_count++] =
                (ta_io_processor_entry){ta_string(value), ta_string("urn:memory")};
        else return 0;
    }
    return options->chart && options->count && options->event;
}

static ta_system_config memory_config(const memory_options *options, uint32_t sessions) {
    /* Each session may hold an event in its mailbox and up to two delayed
     * sends (the job chart's due and attempt timers) with their events at
     * once; the room is the same on both engines. */
    return (ta_system_config){.size = sizeof(ta_system_config),
                              .max_actors = sessions,
                              .max_events = 4 * sessions + 1024,
                              .max_timers = 2 * sessions + 1024,
                              .ticks_per_second = 1000,
                              .tracing = TA_TRACING_DISABLED,
                              .io_processor_count = options->processor_count,
                              .io_processors = options->processors};
}

static double memory_per(int64_t bytes, uint32_t count) { return (double)bytes / count; }

static int64_t memory_call_bytes(const ta_memory_calls *calls, const char *name) {
    for (uint32_t i = 0; i < calls->count; ++i)
        if (!strcmp(calls->names[i], name)) return calls->bytes[i];
    return 0;
}

int main(int argc, char **argv) {
    memory_options options = {0};
    if (!memory_parse(argc, argv, &options)) {
        fprintf(stderr, "usage: %s --engine tinyscript|quickjs --chart FILE --count N --event NAME "
                        "[--field NAME=NUMBER ...] [--processor TYPE ...]\n", argv[0]);
        return 2;
    }
    FILE *f = fopen(options.chart, "rb");
    char *source = f ? read_stream(f) : NULL;
    if (f) fclose(f);
    ta_compile_result *compiled = source ? compile_fixture(options.chart, source, NULL) : NULL;
    ta_image image;
    if (!compiled) return 1;
    ta_string_view bytes = ta_compile_image(compiled);
    if (ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image) != TA_OK) return 1;

    uint32_t sessions = options.count + 1; /* the warm-up session and N */
    ta_system_config config = memory_config(&options, sessions), single = memory_config(&options, 1);
    size_t need, need_single;
    if (ta_system_layout(&image, &config, &need) != TA_OK ||
        ta_system_layout(&image, &single, &need_single) != TA_OK) return 1;

    observation none = {0}, *adapter_stats = &none;
    memory_host host = {0};
    ta_datamodel_vtable wrapped;
    measured.engine = options.engine;
    if (options.engine == MEMORY_QUICKJS) {
        ta_datamodel_ecmascript_config es = {.size = sizeof es, .memory_limit = SIZE_MAX};
        measured.ecmascript = ta_datamodel_ecmascript_new(&es);
        if (!measured.ecmascript) return 1;
        measured.inner = ta_datamodel_ecmascript_vtable();
        host.datamodel = measured.ecmascript;
    } else {
        if (ta_tinyscript_datamodel_new(&(ta_tinyscript_datamodel_config){
                .size = sizeof(ta_tinyscript_datamodel_config), .allocator = ta_compile_default_allocator()},
                &measured_adapter) != TA_OK)
            return 1;
        ta_datamodel_binding adapter = ta_tinyscript_datamodel_binding(measured_adapter);
        measured.inner = adapter.vtable;
        host.datamodel = adapter.datamodel;
        adapter_stats = ta_tinyscript_datamodel_observe(measured_adapter);
    }
    wrapped = memory_vtable(measured.inner);
    ta_datamodel_binding binding = {&wrapped, host.datamodel};
    measured.instance_capacity = options.count;
    measured.instances = calloc(options.count, sizeof *measured.instances);
    uint32_t *actors = calloc(options.count, sizeof *actors);
    void *memory = malloc(need);
    if (!measured.instances || !actors || !memory) return 1;
    char refused[512];
    ta_buffer why = {refused, sizeof refused, 0};
    ta_system_setup setup = {{memory, need}, &image, &config, &binding, 1, 0, &why};
    if (ta_system_init(&setup, &host.system) != TA_OK) {
        /* Why the chart was refused: core's text, then the adapter's (a compile error). */
        ta_string_view adapter = measured_adapter ? ta_tinyscript_datamodel_error(measured_adapter) : (ta_string_view){0};
        fprintf(stderr, "the chart was refused: %.*s %.*s\n", (int)(why.length < sizeof refused ? why.length : sizeof refused),
                refused, (int)adapter.length, adapter.pointer ? adapter.pointer : "");
        return 1;
    }

    uint32_t warm;
    if (!memory_spawn(&host, &warm) || !memory_settle(&host) || !memory_send(&options, &host, warm) ||
        !memory_settle(&host)) {
        fprintf(stderr, "the warm-up session did not run\n");
        return 1;
    }
    memory_sample baseline = memory_sample_now();
    int64_t baseline_free = (int64_t)mallinfo2().fordblks;
    measured.counting = 1;

    measured.phase = MEMORY_SPAWN;
    for (uint32_t done = 0; done < options.count;) {
        uint32_t batch = options.count - done < MEMORY_BATCH ? options.count - done : MEMORY_BATCH;
        for (uint32_t i = 0; i < batch; ++i)
            if (!memory_spawn(&host, &actors[done + i])) return 1;
        if (!memory_settle(&host)) return 1;
        done += batch;
    }
    memory_sample idle = memory_sample_now();
    memory_blocks_sample idle_blocks = memory_blocks_now(&options);

    measured.phase = MEMORY_EVENT;
    for (uint32_t done = 0; done < options.count;) {
        uint32_t batch = options.count - done < MEMORY_BATCH ? options.count - done : MEMORY_BATCH;
        for (uint32_t i = 0; i < batch; ++i)
            if (!memory_send(&options, &host, actors[done + i])) return 1;
        if (!memory_settle(&host)) return 1;
        done += batch;
    }
    memory_sample evented = memory_sample_now();
    memory_blocks_sample evented_blocks = memory_blocks_now(&options);
    measured.counting = 0;

    ta_system_stats system_stats = {.size = sizeof system_stats};
    ta_system_stats_get(host.system, &system_stats);
    ta_chart_stats chart_stats = {.size = sizeof chart_stats};
    ta_system_chart_stats_get(host.system, 0, &chart_stats);

    /* Collected: QuickJS's cycle collector, each realm's mark-compact. The
     * collection's scratch is the adapter's, one per thread. */
    int64_t collected = 0, collected_before = 0;
    if (options.engine == MEMORY_QUICKJS) {
        JS_RunGC(ta_datamodel_ecmascript_js_runtime(measured.ecmascript));
        collected = memory_engine(0) - baseline.engine;
    } else {
        ta_tinyscript_buffer scratch = {malloc(MEMORY_SCRATCH), MEMORY_SCRATCH, 0};
        if (!scratch.data) return 1;
        for (size_t i = 0; i < measured.instance_count; ++i) {
            ta_tinyscript_collection result;
            scratch.length = 0;
            if (ta_tinyscript_collect(memory_realm(measured.instances[i]), scratch, &result) != TA_TINYSCRIPT_OK)
                return 1;
            collected_before += (int64_t)result.before_bytes;
            collected += (int64_t)result.after_bytes;
        }
    }
    memory_sample after_collection = memory_sample_now();
    int64_t reserved_after = 0;
    if (options.engine == MEMORY_TINYSCRIPT)
        for (size_t i = 0; i < measured.instance_count; ++i)
            reserved_after += (int64_t)ta_memory_realm_reserved(memory_realm(measured.instances[i]));

    uint32_t n = options.count;
    const char *engine = options.engine == MEMORY_QUICKJS ? "quickjs" : "tinyscript";
    double region = (double)(need - need_single) / (sessions - 1);
    const ta_memory_calls *calls = ta_memory_calls_now();
    int64_t functions = memory_call_bytes(calls, "create"), declarations = memory_call_bytes(calls, "$tsData");
    printf("%s, %s (%u expressions, %u <data>), %u sessions (bytes per session)\n", engine,
           options.chart, ta_image_expression_count(&image, 0), ta_image_data_count(&image, 0), n);
    printf("  sessions left: %u of %u; ended %llu; errors: execution %llu, adapter %u, guest exceptions %u\n",
           system_stats.actors, sessions, (unsigned long long)host.ended,
           (unsigned long long)chart_stats.errors_execution, adapter_stats->errors, adapter_stats->exceptions);
    printf("  core region reserved          %10.0f\n", region);
    printf("                                      idle   after one event\n");
    printf("  resident (RssAnon)            %10.0f %10.0f\n", memory_per(idle.resident - baseline.resident, n),
           memory_per(evented.resident - baseline.resident, n));
    printf("  malloc chunks                 %10.0f %10.0f\n", memory_per(idle.heap - baseline.heap, n),
           memory_per(evented.heap - baseline.heap, n));
    printf("  engine heap                   %10.0f %10.0f\n", memory_per(idle.engine - baseline.engine, n),
           memory_per(evented.engine - baseline.engine, n));
    for (int e = 0; e < MEMORY_ENTRIES; ++e)
        printf("    %-12s engine %+9.0f %+9.0f   malloc %+9.0f %+9.0f\n", memory_entry_names[e],
               memory_per(measured.engine_added[e][MEMORY_SPAWN], n),
               memory_per(measured.engine_added[e][MEMORY_EVENT], n),
               memory_per(measured.heap_added[e][MEMORY_SPAWN], n),
               memory_per(measured.heap_added[e][MEMORY_EVENT], n));
    printf("  malloc free (glibc)           %10.0f %10.0f\n", memory_per(idle_blocks.free - baseline_free, n),
           memory_per(evented_blocks.free - baseline_free, n));
    if (options.engine == MEMORY_TINYSCRIPT) {
        printf("  realm blocks: record %.0f %.0f; main %.0f %.0f (live %.0f %.0f); overflow %.0f %.0f\n",
               memory_per((int64_t)idle_blocks.blocks.record, n), memory_per((int64_t)evented_blocks.blocks.record, n),
               memory_per((int64_t)idle_blocks.blocks.main, n), memory_per((int64_t)evented_blocks.blocks.main, n),
               memory_per((int64_t)idle_blocks.blocks.live, n), memory_per((int64_t)evented_blocks.blocks.live, n),
               memory_per((int64_t)idle_blocks.blocks.overflow, n), memory_per((int64_t)evented_blocks.blocks.overflow, n));
    }
    if (options.engine == MEMORY_TINYSCRIPT) {
        ta_memory_realm parts = {0};
        int64_t heap = 0, handles = 0;
        for (size_t i = 0; i < measured.instance_count; ++i) {
            ta_memory_realm realm =
                ta_memory_realm_of(memory_realm(measured.instances[i]));
            parts.header = realm.header;
            heap += (int64_t)realm.heap;
            handles += (int64_t)realm.handles;
        }
        printf("  realm: workspace reserved %.0f; header %zu (invocation %zu); "
               "create's functions %.0f, declarations %.0f\n",
               memory_per(measured.workspace_reserved, n), parts.header,
               ta_memory_invocation_bytes(),
               memory_per(functions, n), memory_per(declarations, n));
        printf("  create, by the adapter's call (realm bytes per session, calls per session):\n");
        for (uint32_t i = 0; i < calls->count; ++i)
            printf("    %-20s %+9.0f  %5.1f\n", calls->names[i], memory_per(calls->bytes[i], n),
                   (double)calls->times[i] / n);
        printf("  realm after collection: heap and handles %.0f (before %.0f); arena %.0f, handles %.0f; "
               "blocks reserved %.0f\n",
               memory_per(collected, n), memory_per(collected_before, n), memory_per(heap, n),
               memory_per(handles, n), memory_per(reserved_after, n));
    } else
        printf("  engine heap after JS_RunGC    %10.0f\n", memory_per(collected, n));
    printf("  resident after collection     %10.0f\n",
           memory_per(after_collection.resident - baseline.resident, n));
    printf("csv,%s,%s,%u,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%.0f,%u,%llu\n",
           engine, options.chart, n, region,
           memory_per(idle.resident - baseline.resident, n), memory_per(evented.resident - baseline.resident, n),
           memory_per(idle.heap - baseline.heap, n), memory_per(evented.heap - baseline.heap, n),
           memory_per(idle.engine - baseline.engine, n), memory_per(evented.engine - baseline.engine, n),
           memory_per(measured.engine_added[MEMORY_CREATE][MEMORY_SPAWN], n),
           memory_per(measured.engine_added[MEMORY_INIT_DATA][MEMORY_SPAWN], n),
           memory_per(measured.engine_added[MEMORY_BIND_EVENT][MEMORY_EVENT], n),
           memory_per(measured.engine_added[MEMORY_EVALUATE][MEMORY_SPAWN] +
                      measured.engine_added[MEMORY_EVALUATE][MEMORY_EVENT], n),
           memory_per(functions, n), memory_per(declarations, n),
           memory_per(measured.workspace_reserved, n), memory_per(collected, n),
           memory_per(after_collection.resident - baseline.resident, n), system_stats.actors,
           (unsigned long long)host.ended);
    ta_system_deinit(host.system);
    return 0;
}
