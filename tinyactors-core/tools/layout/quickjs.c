/* ta-layout-quickjs: what sessions of a chart add to the "ecmascript"
 * datamodel, measured, for `mise run layout` to check its costs against.
 *
 *   ta-layout-quickjs FILE COUNT
 *       Runs one segment of FILE's image (SCXML, compiled first) on the
 *       ECMAScript datamodel, with the address base a host named "memory"
 *       gives its segments. After warm sessions, it starts COUNT more, sends
 *       each one event "message" with the data {"text": "hello"}, and makes
 *       COUNT payloads of the same data, and prints what each step added:
 *
 *         instance BYTES                   the chart's instance in the core
 *         serials FIRST LAST               the started sessions' serials
 *         started BYTES BLOCKS TABLES      COUNT sessions, started
 *         event BYTES BLOCKS TABLES        one event to each, handled
 *         payload BYTES BLOCKS TABLES      COUNT payloads, held
 *
 *       BYTES and BLOCKS are quickjs's heap as the datamodel's allocator
 *       counts it (ta_datamodel_ecmascript_heap_bytes, _heap_blocks), and
 *       TABLES its C tables (ta_datamodel_ecmascript_stats' table_bytes).
 *
 * It is built with the flags the bindings compile quickjs with, so its
 * heap is the one they ship (mise/tasks/layout). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <tinyactors/compile.h>
#include <tinyactors/core.h>
#include <tinyactors/datamodel_ecmascript.h>
#include <tinyactors/image.h>
#include <tinyactors/system.h>

enum { WARM = 64, BATCH = 1000 };

/* {"text": "hello"} in CBOR, the memory program's data */
static const unsigned char hello[] = {0xa1, 0x64, 't', 'e', 'x', 't', 0x65, 'h', 'e', 'l', 'l', 'o'};
static const char base[] = "tinyactors://memory/";

/* A segment of one image on one ECMAScript datamodel. */
typedef struct segment {
    ta_datamodel_ecmascript *ecmascript;
    ta_system *system;
    void *memory;
} segment;

/* What the datamodel holds at one moment. */
typedef struct held {
    size_t bytes, blocks;
    uint64_t tables;
} held;

static held held_now(const segment *s) {
    ta_datamodel_ecmascript_stats stats;
    memset(&stats, 0, sizeof stats);
    stats.size = sizeof stats;
    ta_datamodel_ecmascript_stats_get(s->ecmascript, &stats);
    return (held){ta_datamodel_ecmascript_heap_bytes(s->ecmascript),
                  ta_datamodel_ecmascript_heap_blocks(s->ecmascript), stats.table_bytes};
}

static void held_print(const char *step, held before, held after) {
    printf("%s %zu %zu %llu\n", step, after.bytes - before.bytes, after.blocks - before.blocks,
           (unsigned long long)(after.tables - before.tables));
}

/* Runs until idle, acknowledging every effect. */
static int drain(segment *s) {
    for (;;) {
        ta_run run = ta_system_run(s->system, 1000000);
        const ta_effect *effects = NULL;
        ta_system_effects_ack(s->system, ta_system_effects(s->system, &effects));
        if (run.status == TA_RUN_IDLE) return 1;
        if (run.status != TA_RUN_YIELDED && run.status != TA_RUN_EFFECTS_FULL &&
            run.status != TA_RUN_EFFECTS)
            return 0;
    }
}

static int spawn(segment *s, uint32_t *actor) {
    return ta_system_spawn(s->system, &(ta_spawn){0, 0, {NULL, 0}, 0, {NULL, 0}}, actor) == TA_OK;
}

static int payload(segment *s, ta_payload *out) {
    return ta_datamodel_ecmascript_vtable()->from_wire(s->ecmascript, (ta_bytes){hello, sizeof hello},
                                                       out) == TA_OK;
}

static int send_message(segment *s, uint32_t actor) {
    ta_event_in in;
    memset(&in, 0, sizeof in);
    in.size = sizeof in;
    in.target = actor;
    in.name = (ta_string_view){"message", 7};
    return payload(s, &in.data) && ta_system_send(s->system, &in) == TA_OK;
}

static uint64_t serial_of(segment *s, uint32_t actor) {
    ta_actor_info info;
    memset(&info, 0, sizeof info);
    info.size = sizeof info;
    return ta_actor_info_get(s->system, actor, &info) == TA_OK ? info.serial : 0;
}

/* The image's segment, sized for `count` sessions and their events. */
static int segment_open(segment *s, const ta_image *image, uint32_t count) {
    s->ecmascript = ta_datamodel_ecmascript_new(NULL);
    ta_datamodel_binding binding = ta_datamodel_ecmascript_binding(s->ecmascript);
    ta_system_config config;
    memset(&config, 0, sizeof config);
    config.size = sizeof config;
    config.max_actors = count + WARM + 1;
    /* each handled event stays its actor's _event until the next one */
    config.max_events = count + 2 * BATCH + WARM;
    config.base = (ta_string_view){base, sizeof base - 1};
    size_t bytes = 0;
    if (ta_system_layout(image, &config, &bytes) != TA_OK) return 0;
    s->memory = malloc(bytes);
    return s->memory &&
           ta_system_init(&(ta_system_setup){{s->memory, bytes}, image, &config, &binding, 1, 0, NULL},
                          &s->system) == TA_OK &&
           ta_system_boot(s->system) == TA_OK;
}

static int measure(segment *s, uint32_t count) {
    uint32_t *actors = (uint32_t *)calloc(count, sizeof *actors);
    ta_payload *payloads = (ta_payload *)calloc(count, sizeof *payloads);
    if (!actors || !payloads) return 0;
    /* warm: the chart's code compiled, its shapes and atoms made, an event handled */
    uint32_t warm = 0;
    for (uint32_t i = 0; i < WARM; i++)
        if (!spawn(s, &warm)) return 0;
    if (!drain(s) || !send_message(s, warm) || !drain(s)) return 0;
    held before = held_now(s);
    for (uint32_t i = 0; i < count; i++)
        if (!spawn(s, &actors[i]) || (i % BATCH == BATCH - 1 && !drain(s))) return 0;
    if (!drain(s)) return 0;
    held started = held_now(s);
    for (uint32_t i = 0; i < count; i++)
        if (!send_message(s, actors[i]) || (i % BATCH == BATCH - 1 && !drain(s))) return 0;
    if (!drain(s)) return 0;
    held event = held_now(s);
    for (uint32_t i = 0; i < count; i++)
        if (!payload(s, &payloads[i])) return 0;
    held payloads_held = held_now(s);
    printf("serials %llu %llu\n", (unsigned long long)serial_of(s, actors[0]),
           (unsigned long long)serial_of(s, actors[count - 1]));
    held_print("started", before, started);
    held_print("event", started, event);
    held_print("payload", event, payloads_held);
    for (uint32_t i = 0; i < count; i++)
        ta_datamodel_ecmascript_vtable()->release(s->ecmascript, payloads[i]);
    free(payloads);
    free(actors);
    return 1;
}

/* The whole file at `path`, NUL-terminated, in a block of its own (freed by
 * the caller); NULL when it cannot be read. */
static char *file_read(const char *path) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    long length = fseek(file, 0, SEEK_END) == 0 ? ftell(file) : -1;
    char *text = length >= 0 && fseek(file, 0, SEEK_SET) == 0 ? (char *)malloc((size_t)length + 1) : NULL;
    if (text && fread(text, 1, (size_t)length, file) != (size_t)length) {
        free(text);
        text = NULL;
    }
    if (text) text[length] = 0;
    fclose(file);
    return text;
}

int main(int argc, char **argv) {
    char *end = NULL;
    unsigned long count = argc == 3 ? strtoul(argv[2], &end, 10) : 0;
    if (argc != 3 || !count || *end || count > 1000000) {
        fputs("usage: ta-layout-quickjs FILE.scxml COUNT\n", stderr);
        return 2;
    }
    char *text = file_read(argv[1]);
    if (!text) {
        fprintf(stderr, "ta-layout-quickjs: cannot read %s\n", argv[1]);
        return 1;
    }
    ta_source source = {{argv[1], (uint32_t)strlen(argv[1])}, {text, (uint32_t)strlen(text)}};
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    ta_compile_result *result = NULL;
    ta_image image;
    segment s;
    memset(&s, 0, sizeof s);
    int ok = ta_compile_charts(&options, (ta_source_list){&source, 1}, &result) == TA_OK;
    if (ok) {
        ta_string_view bytes = ta_compile_image(result);
        ok = ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &image) == TA_OK &&
             segment_open(&s, &image, (uint32_t)count);
        if (ok) printf("instance %zu\n", ta_core_instance_size(&image, 0));
        ok = ok && measure(&s, (uint32_t)count);
    }
    if (!ok) fprintf(stderr, "ta-layout-quickjs: %s did not run\n", argv[1]);
    if (s.system) ta_system_deinit(s.system);
    if (s.ecmascript) ta_datamodel_ecmascript_free(s.ecmascript);
    free(s.memory);
    ta_compile_free(result);
    free(text);
    return ok ? 0 : 1;
}
