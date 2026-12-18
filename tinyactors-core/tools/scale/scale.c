/* ta-scale: what each host operation costs at a population, for the scaling
 * gate (`mise run scale` in tinyactors-core, tools/scale/README.md).
 *
 *   ta-scale POPULATION SCENARIO
 *       Makes a host of POPULATION actors of an order chart on the null
 *       datamodel (core's work alone: no engine), each with a timer
 *       pending, in SCENARIO: "resident" (every actor in memory) or
 *       "hibernated" (all but the first RESIDENT hibernated, their blobs
 *       kept by this program, woken when the host asks: the population
 *       grows, the resident set does not). Then it runs each
 *       operation BATCH times on actors drawn from a seeded generator, each
 *       operation's calls inside one call of scale_measured, and prints for
 *       each "measure <operation> <calls>", in the order measured. Run
 *       under callgrind with
 *           --collect-atstart=no --toggle-collect=scale_measured
 *           --dump-after=scale_measured
 *       each dump is one operation's instructions, in the same order; the
 *       task divides them by the calls. It prints "memory <bytes>" too: the
 *       bytes the host held after the population was made, by a counting
 *       allocator.
 *
 *   ta-scale --throughput POPULATION SCENARIO
 *       The same host, natively: events processed a second, one event to
 *       each of BATCH actors at a time, for a second ("throughput
 *       <events a second>"). A report, not a gate: time depends on the
 *       machine.
 *
 * It calls only public functions. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <tinyactors/cbor.h>
#include <tinyactors/compile.h>
#include <tinyactors/host.h>
#include <tinyactors/runtime.h>

/* An order: open until paid, a reminder armed at entry (the timer each
 * actor holds), an item added (an event that changes nothing but runs a
 * transition), a reminder asked for again (a timer armed). */
static const char chart[] =
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' version='1.0' datamodel='null' name='order' initial='open'>"
    "<state id='open'>"
    "<onentry><send event='expire' delay='86400s'/></onentry>"
    "<transition event='item'/>"
    "<transition event='remind'><send event='reminder' delay='3600s'/></transition>"
    "<transition event='reminder'/>"
    "<transition event='pay' target='paid'/>"
    "<transition event='expire' target='expired'/>"
    "</state>"
    "<state id='paid'><transition event='refund' target='open'/></state>"
    "<final id='expired'/>"
    "</scxml>";

enum {
    BATCH = 256,          /* calls of each operation */
    SLACK = 8 * BATCH,    /* room in the pools above the population, so no measured call grows one */
    RESIDENT = 4 * BATCH, /* the hibernated scenario keeps its first this many actors in memory */
    NAME_ROOM = 32,
};

static const uint32_t run_budget = 1u << 24;

/* ---- a counting allocator over the C library's -------------------------------- */

typedef struct counted {
    ta_allocator inner;
    size_t held;
} counted;

static void *counted_alloc(void *context, size_t size, size_t align) {
    counted *count = context;
    void *block = count->inner.alloc(count->inner.context, size, align);
    if (block) count->held += size;
    return block;
}

static void counted_free(void *context, void *block, size_t size) {
    counted *count = context;
    if (block) count->held -= size;
    count->inner.free(count->inner.context, block, size);
}

/* ---- the bench -------------------------------------------------------------------- */

typedef struct blob {
    unsigned char *bytes;
    size_t length;
} blob;

typedef struct bench {
    ta_host *host;
    ta_host_chart_ref chart;
    uint32_t population;
    uint32_t resident; /* the actors drawn as resident are below this index */
    uint32_t spawned; /* the population and the actors the spawn operation added */
    uint64_t *sessions;
    uint32_t *slots; /* an open-addressing table of index + 1 by session: the bench's own lookups stay O(1) */
    uint32_t slot_mask;
    blob *blobs;              /* a hibernated actor's, by index; NULL bytes: resident */
    uint64_t now;             /* the simulated clock, in nanoseconds */
    uint64_t random;          /* the generator's state */
    uint32_t chosen[BATCH];   /* the actors of the operation being measured */
    uint64_t found[BATCH];    /* answers kept, so no call is optimized away */
    ta_event_in events[BATCH];
    counted memory;
} bench;

static uint32_t draw(bench *b, uint32_t bound) {
    b->random = b->random * 6364136223846793005ull + 1442695040888963407ull;
    return (uint32_t)((b->random >> 33) % bound);
}

static void fail(const char *what, ta_status status) {
    const char *name = ta_status_name(status);
    fprintf(stderr, "ta-scale: %s: %s\n", what, name ? name : "unknown status");
    exit(1);
}

static uint32_t slot_of(const bench *b, uint64_t session) {
    return (uint32_t)((session * 0x9e3779b97f4a7c15ull) >> 32) & b->slot_mask;
}

static void remember(bench *b, uint32_t index) {
    uint32_t slot = slot_of(b, b->sessions[index]);
    while (b->slots[slot]) slot = (slot + 1) & b->slot_mask;
    b->slots[slot] = index + 1;
}

static uint32_t index_of(const bench *b, uint64_t session) {
    for (uint32_t slot = slot_of(b, session); b->slots[slot]; slot = (slot + 1) & b->slot_mask)
        if (b->sessions[b->slots[slot] - 1] == session) return b->slots[slot] - 1;
    fprintf(stderr, "ta-scale: session %llu is none of ours\n", (unsigned long long)session);
    exit(1);
}

static void wake(bench *b, uint64_t session) {
    blob *kept = &b->blobs[index_of(b, session)];
    if (!kept->bytes) return;
    ta_status status = ta_host_wake(b->host, session, (ta_bytes){kept->bytes, kept->length});
    if (status != TA_OK) fail("wake", status);
    free(kept->bytes);
    kept->bytes = NULL;
}

/* Every batch: a WAKE is answered with the actor's blob; the rest needs nothing. */
static void drain(bench *b) {
    const ta_host_effect *effects;
    uint32_t count;
    while ((count = ta_host_effects(b->host, &effects)) > 0) {
        for (uint32_t i = 0; i < count; i++)
            if (ta_host_effect_number(b->host, i, TA_EFFECT_FIELD_KIND) == TA_EFFECT_WAKE)
                wake(b, ta_host_effect_number(b->host, i, TA_EFFECT_FIELD_SESSION));
        ta_host_effects_ack(b->host);
    }
}

static void run_until_idle(bench *b) {
    for (;;) {
        drain(b);
        b->now += 1000;
        ta_host_advance_time(b->host, (ta_system_time){b->now, b->now});
        ta_run run = ta_host_run(b->host, run_budget);
        drain(b);
        if (run.status == TA_RUN_IDLE) return;
        if (run.status == TA_RUN_FAULT) fail("run", (ta_status)run.detail);
        if (run.status == TA_RUN_EXHAUSTED) fail("run: the allocator refused", TA_ERROR_NO_MEMORY);
    }
}

static void name_of(uint32_t index, char *room) {
    snprintf(room, NAME_ROOM, "order-%u", index);
}

static void spawn_one(bench *b) {
    char name[NAME_ROOM];
    name_of(b->spawned, name);
    ta_spawn spawn = {b->chart.segment, b->chart.chart, {name, (uint32_t)strlen(name)}, 0, {NULL, 0}};
    ta_status status = ta_host_spawn(b->host, &spawn, &b->sessions[b->spawned]);
    if (status != TA_OK) fail("spawn", status);
    remember(b, b->spawned);
    b->spawned++;
}

static void hibernate_one(bench *b, uint32_t index) {
    ta_bytes out = {NULL, 0};
    ta_status status = ta_host_hibernate(b->host, b->sessions[index], &out);
    if (status != TA_OK) fail("hibernate", status);
    blob *kept = &b->blobs[index];
    kept->bytes = malloc(out.length ? out.length : 1);
    if (!kept->bytes) fail("hibernate: a copy of the blob", TA_ERROR_NO_MEMORY);
    memcpy(kept->bytes, out.pointer, out.length);
    kept->length = out.length;
    ta_host_effects_ack(b->host); /* the blob's batch: taken outside a drain, it is ours to end */
}

/* `count` distinct resident actors of the population into b->chosen. */
static void choose_resident(bench *b, uint32_t count) {
    for (uint32_t taken = 0; taken < count;) {
        uint32_t index = draw(b, b->resident);
        int again = b->blobs[index].bytes != NULL;
        for (uint32_t i = 0; i < taken && !again; i++) again = b->chosen[i] == index;
        if (!again) b->chosen[taken++] = index;
    }
}

/* `count` actors of the population, resident or not, into b->chosen. */
static void choose_any(bench *b, uint32_t count) {
    for (uint32_t i = 0; i < count; i++) b->chosen[i] = draw(b, b->population);
}

static void send_to_chosen(bench *b, const char *event) {
    for (uint32_t i = 0; i < BATCH; i++) {
        ta_event_in in;
        memset(&in, 0, sizeof in);
        in.size = sizeof in;
        in.session = b->sessions[b->chosen[i]];
        in.name = (ta_string_view){event, (uint32_t)strlen(event)};
        ta_status status = ta_host_send(b->host, &in);
        if (status != TA_OK) fail("send", status);
    }
}

/* ---- the operations --------------------------------------------------------------- */

static void operation_spawn(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) spawn_one(b);
    run_until_idle(b);
}

static void operation_event(bench *b) {
    send_to_chosen(b, "item");
    run_until_idle(b);
}

static void operation_timer(bench *b) {
    send_to_chosen(b, "remind");
    run_until_idle(b);
}

static void operation_send_many(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) {
        memset(&b->events[i], 0, sizeof b->events[i]);
        b->events[i].size = sizeof b->events[i];
        b->events[i].session = b->sessions[b->chosen[i]];
        b->events[i].name = ta_string("item");
    }
    if (ta_host_send_many(b->host, b->events, BATCH) != BATCH) fail("send_many", TA_ERROR_INVALID);
    run_until_idle(b);
}

static void operation_by_name(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) {
        char name[NAME_ROOM];
        name_of(b->chosen[i], name);
        b->found[i] = ta_host_actor_by_name(b->host, (ta_string_view){name, (uint32_t)strlen(name)});
    }
}

static void operation_locate(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) {
        ta_host_location where;
        b->found[i] = ta_host_locate(b->host, b->sessions[b->chosen[i]], &where) == TA_OK ? where.actor : 0;
    }
}

static void operation_hibernate(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) hibernate_one(b, b->chosen[i]);
    drain(b);
}

static void operation_wake(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) wake(b, b->sessions[b->chosen[i]]);
}

static void operation_sweep(bench *b) {
    b->found[0] = ta_host_sweep(b->host, BATCH, (ta_uint64_array){b->found, BATCH});
}

static void operation_terminate(bench *b) {
    for (uint32_t i = 0; i < BATCH; i++) {
        ta_status status = ta_host_terminate(b->host, b->sessions[b->chosen[i]]);
        if (status != TA_OK) fail("terminate", status);
    }
    run_until_idle(b);
}

typedef struct operation {
    const char *name;
    void (*run)(bench *b);
    void (*choose)(bench *b, uint32_t count);
} operation;

/* In this order: those that change nothing for the next first; terminate last. */
static const operation operations[] = {
    {"spawn", operation_spawn, NULL},
    {"event", operation_event, choose_resident},
    {"event (any actor)", operation_event, choose_any},
    {"send_many", operation_send_many, choose_resident},
    {"timer armed", operation_timer, choose_resident},
    {"actor by name", operation_by_name, choose_any},
    {"locate", operation_locate, choose_any},
    {"sweep (a page)", operation_sweep, NULL},
    {"hibernate", operation_hibernate, choose_resident},
    {"wake", operation_wake, NULL}, /* the actors hibernate just hibernated */
    {"terminate", operation_terminate, choose_resident},
};

/* What callgrind counts: one operation's calls, inside one call of it. Not
 * static, never inlined, so the function keeps its name in the binary. */
__attribute__((noinline)) void scale_measured(bench *b, const operation *which);
__attribute__((noinline)) void scale_measured(bench *b, const operation *which) {
    which->run(b);
}

/* ---- the host ------------------------------------------------------------------- */

static ta_bytes config_of(ta_cbor_writer *writer, uint32_t capacity) {
    ta_cbor_write_map(writer, 2);
    ta_cbor_write_text(writer, ta_string("systemID"));
    ta_cbor_write_text(writer, ta_string("scale"));
    ta_cbor_write_text(writer, ta_string("system"));
    ta_cbor_write_map(writer, 4);
    ta_cbor_write_text(writer, ta_string("maxActors"));
    ta_cbor_write_uint(writer, capacity);
    ta_cbor_write_text(writer, ta_string("maxTimers"));
    ta_cbor_write_uint(writer, 2 * (uint64_t)capacity);
    /* a pending timer holds its event: as many as the timers, or the pool
     * grows while the population is made, and the bytes per actor measure
     * where its doublings stopped */
    ta_cbor_write_text(writer, ta_string("maxEvents"));
    ta_cbor_write_uint(writer, 2 * (uint64_t)capacity);
    ta_cbor_write_text(writer, ta_string("ticksPerSecond"));
    ta_cbor_write_uint(writer, 1000000000u);
    ta_bytes bytes = {NULL, 0};
    if (ta_cbor_writer_bytes(writer, &bytes) != TA_OK) fail("config", TA_ERROR_NO_MEMORY);
    return bytes;
}

static void make_host(bench *b) {
    ta_allocator system_allocator = ta_runtime_malloc();
    ta_compile_options options = {sizeof options, 0, system_allocator, NULL, NULL, NULL};
    ta_source source = {ta_string("order.scxml"), {chart, sizeof chart - 1}};
    ta_compile_result *compiled = NULL;
    ta_status status = ta_compile_charts(&options, (ta_source_list){&source, 1}, &compiled);
    if (status != TA_OK) fail("compile", status);
    ta_string_view image = ta_compile_image(compiled);

    b->memory = (counted){system_allocator, 0};
    ta_allocator allocator = {&b->memory, counted_alloc, counted_free};
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){NULL, 0, 0}, &system_allocator);
    ta_bytes config = config_of(&writer, b->population + SLACK);
    ta_host_environment environment = {sizeof environment, 0, NULL, allocator, NULL, NULL, 0};
    status = ta_host_create(config, &environment, &b->host);
    ta_cbor_writer_free(&writer);
    if (status != TA_OK) fail("host", status);

    uint32_t segment = 0;
    ta_host_image_input added = {{image.pointer, image.length}, NULL};
    status = ta_host_add_image(b->host, &added, &segment);
    if (status != TA_OK) fail("image", status);
    ta_compile_free(compiled);
    status = ta_host_chart(b->host, ta_string("order"), &b->chart);
    if (status != TA_OK) fail("chart", status);
}

static void populate(bench *b, int hibernated) {
    uint32_t capacity = b->population + SLACK;
    b->sessions = calloc(capacity, sizeof *b->sessions);
    b->blobs = calloc(capacity, sizeof *b->blobs);
    uint32_t slots = 1;
    while (slots < 2 * capacity) slots *= 2;
    b->slots = calloc(slots, sizeof *b->slots);
    b->slot_mask = slots - 1;
    if (!b->sessions || !b->blobs || !b->slots) fail("the bench's tables", TA_ERROR_NO_MEMORY);
    make_host(b);
    while (b->spawned < b->population) {
        uint32_t end = b->spawned + 4096 < b->population ? b->spawned + 4096 : b->population;
        while (b->spawned < end) spawn_one(b);
        run_until_idle(b);
    }
    if (hibernated)
        for (uint32_t i = 0; i < b->population; i++)
            if (i >= RESIDENT) hibernate_one(b, i);
    drain(b);
    /* the sweep's hand starts on a host that has run since */
    run_until_idle(b);
}

static int usage(void) {
    fprintf(stderr, "usage: ta-scale [--throughput] POPULATION resident|hibernated\n");
    return 2;
}

static int throughput(bench *b) {
    uint64_t start = ta_runtime_now_ns();
    uint64_t events = 0;
    double seconds = 0;
    while (seconds < 1.0) {
        choose_resident(b, BATCH);
        operation_event(b);
        events += BATCH;
        seconds = (double)(ta_runtime_now_ns() - start) / 1e9;
    }
    printf("throughput %.0f\n", (double)events / seconds);
    return 0;
}

int main(int count, char **arguments) {
    int timed = count > 1 && strcmp(arguments[1], "--throughput") == 0;
    if (count != 3 + timed) return usage();
    char *end = NULL;
    unsigned long population = strtoul(arguments[1 + timed], &end, 10);
    const char *scenario = arguments[2 + timed];
    int hibernated = strcmp(scenario, "hibernated") == 0;
    if (!*arguments[1 + timed] || *end || population < 2 * RESIDENT || population > 4000000 ||
        (!hibernated && strcmp(scenario, "resident") != 0))
        return usage();

    static bench b;
    b.population = (uint32_t)population;
    b.resident = hibernated ? RESIDENT : b.population;
    b.random = 0x9e3779b97f4a7c15ull;
    populate(&b, hibernated);
    printf("memory %zu\n", b.memory.held);
    if (timed) return throughput(&b);

    for (size_t i = 0; i < sizeof operations / sizeof operations[0]; i++) {
        if (operations[i].choose) operations[i].choose(&b, BATCH);
        scale_measured(&b, &operations[i]);
        printf("measure %s %u\n", operations[i].name, BATCH);
    }
    ta_host_free(b.host);
    return 0;
}
