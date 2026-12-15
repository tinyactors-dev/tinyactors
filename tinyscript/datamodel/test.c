/* The datamodel library's own tests (datamodel.h), through core's system: a datamodel is made and
 * freed through the allocator its configuration gives, and nothing else; a session keeps its values
 * across hibernation; a chart that uses promises attaches and its awaits go on; XML content is a document read with txml; a value outside the value table (a
 * function) refuses hibernation and names the variable. The W3C suite and the scenarios run the rest
 * (scxml-test, scxml-conform). Tests may use the C library. */
#include "datamodel.h"

#include <tinyactors/cbor.h>
#include <tinyactors/compile.h>
#include <tinyactors/system.h>

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* An allocator that counts what is live, and refuses once its budget is spent. */
typedef struct {
    size_t live, blocks, budget;
} counting;

static void *counting_alloc(void *context, size_t size, size_t align) {
    counting *count = context;
    (void)align;
    if (count->blocks >= count->budget) return NULL;
    void *block = malloc(size);
    if (block) {
        count->live += size;
        ++count->blocks;
    }
    return block;
}

static void counting_free(void *context, void *block, size_t size) {
    counting *count = context;
    if (!block) return;
    count->live -= size;
    free(block);
}

static ta_allocator counting_allocator(counting *count) {
    return (ta_allocator){count, counting_alloc, counting_free};
}

static int failures;
static int passes;

static void check(bool ok, const char *what) {
    if (ok) ++passes;
    if (!ok) {
        ++failures;
        fprintf(stderr, "FAIL %s\n", what);
    }
}

static bool same(ta_string_view s, const char *text) {
    return s.length == strlen(text) && !memcmp(s.pointer, text, s.length);
}

static bool holds(ta_string_view s, const char *text) {
    size_t length = strlen(text);
    for (size_t at = 0; at + length <= s.length; ++at)
        if (!memcmp(s.pointer + at, text, length)) return true;
    return false;
}

/* A system of one chart, on a datamodel of a counting allocator. */
typedef struct {
    counting count;
    ta_tinyscript_datamodel *datamodel;
    ta_compile_result *compiled;
    ta_image image;
    ta_system *system;
    void *memory;
    uint32_t actor;
    char log[256];   /* the last <log>'s text */
    char logs[1024]; /* every <log>'s text since the last send, each ended by '|' */
} fixture;

static bool fixture_open(fixture *f, const char *chart) {
    memset(f, 0, sizeof *f);
    f->count.budget = SIZE_MAX;
    ta_compile_options options = {.size = sizeof options};
    ta_source source = {ta_string("order.scxml"), ta_string(chart)};
    size_t need = 0;
    ta_system_config config = {.size = sizeof config, .ticks_per_second = 1000};
    if (ta_compile_charts(&options, (ta_source_list){&source, 1}, &f->compiled) != TA_OK) return false;
    ta_string_view bytes = ta_compile_image(f->compiled);
    if (ta_image_open((ta_bytes){bytes.pointer, bytes.length}, &f->image) != TA_OK ||
        ta_tinyscript_datamodel_new(&(ta_tinyscript_datamodel_config){
            .size = sizeof(ta_tinyscript_datamodel_config), .allocator = counting_allocator(&f->count)},
            &f->datamodel) != TA_OK ||
        ta_system_layout(&f->image, &config, &need) != TA_OK || !(f->memory = malloc(need)))
        return false;
    ta_datamodel_binding binding = ta_tinyscript_datamodel_binding(f->datamodel);
    ta_system_setup setup = {{f->memory, need}, &f->image, &config, &binding, 1, 0, NULL};
    uint32_t cursor = 0;
    return ta_system_init(&setup, &f->system) == TA_OK && ta_system_boot(f->system) == TA_OK &&
           ta_system_actors(f->system, &cursor, (ta_uint32_array){&f->actor, 1}) == 1;
}

/* Runs until idle; the last <log> of the run is kept. */
static bool fixture_run(fixture *f) {
    for (unsigned step = 0; step < 100; ++step) {
        ta_run result = ta_system_run(f->system, 100000);
        const ta_effect *effects;
        uint32_t n = ta_system_effects(f->system, &effects);
        for (uint32_t i = 0; i < n; ++i)
            if (effects[i].kind == TA_EFFECT_LOG) {
                snprintf(f->log, sizeof f->log, "%.*s", (int)effects[i].event.length, effects[i].event.pointer);
                size_t used = strlen(f->logs);
                snprintf(f->logs + used, sizeof f->logs - used, "%s|", f->log);
            }
        ta_system_effects_ack(f->system, n);
        if (result.status == TA_RUN_IDLE) return true;
        if (result.status == TA_RUN_FAULT) return false;
    }
    return false;
}

/* An event whose data is these CBOR bytes, made a payload by the datamodel; none for no bytes. */
static bool fixture_send_data(fixture *f, const char *name, ta_bytes data) {
    f->log[0] = f->logs[0] = 0;
    ta_payload payload = 0;
    ta_datamodel_binding binding = ta_tinyscript_datamodel_binding(f->datamodel);
    if (data.length && binding.vtable->from_wire(binding.datamodel, data, &payload) != TA_OK) return false;
    ta_event_in event = {.size = sizeof event, .target = f->actor, .name = ta_string(name), .data = payload};
    return ta_system_send(f->system, &event) == TA_OK && fixture_run(f);
}

/* An event with CBOR data {"n": n}. */
static bool fixture_send(fixture *f, const char *name, uint64_t n) {
    uint8_t bytes[16];
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){bytes, sizeof bytes, 0}, NULL);
    ta_cbor_write_map(&writer, 1);
    ta_cbor_write_text(&writer, ta_string("n"));
    ta_cbor_write_uint(&writer, n);
    ta_bytes data;
    return ta_cbor_writer_bytes(&writer, &data) == TA_OK && fixture_send_data(f, name, data);
}

static void fixture_close(fixture *f, const char *what) {
    if (f->system) ta_system_deinit(f->system);
    unsigned live_payloads = f->datamodel ? ta_tinyscript_datamodel_observe(f->datamodel)->live_payloads : 0;
    ta_tinyscript_datamodel_free(f->datamodel);
    free(f->memory);
    ta_compile_free(f->compiled);
    check(!live_payloads, what);
    check(f->count.live == 0, what);
}

static const char order_chart[] =
    "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
    "<datamodel><data id=\"order\" expr=\"({id: 'A-17', items: 2, history: []})\"/></datamodel>"
    "<state id=\"open\">"
    "<transition event=\"add\"><script>order.items += _event.data.n; order.history.push(_event.data.n);</script>"
    "<log label=\"order\" expr=\"order.id + ' ' + order.items + ' ' + order.history.join(',')\"/></transition>"
    "</state></scxml>";

static void test_config(void) {
    ta_tinyscript_datamodel *datamodel = (ta_tinyscript_datamodel *)&datamodel;
    check(ta_tinyscript_datamodel_new(NULL, &datamodel) == TA_ERROR_INVALID && !datamodel, "a config is needed");
    check(ta_tinyscript_datamodel_new(&(ta_tinyscript_datamodel_config){.size = 4}, &datamodel) == TA_ERROR_INVALID,
          "a short config is refused");
    check(ta_tinyscript_datamodel_new(&(ta_tinyscript_datamodel_config){.size = sizeof(ta_tinyscript_datamodel_config)},
                                      &datamodel) == TA_ERROR_INVALID, "an allocator is needed");
    /* An allocator that refuses at each point of the datamodel's creation: nothing stays allocated. */
    for (size_t budget = 0; budget < 8; ++budget) {
        counting count = {.budget = budget};
        ta_status status = ta_tinyscript_datamodel_new(
            &(ta_tinyscript_datamodel_config){.size = sizeof(ta_tinyscript_datamodel_config),
                                              .allocator = counting_allocator(&count)}, &datamodel);
        if (status == TA_OK) ta_tinyscript_datamodel_free(datamodel);
        else check(status == TA_ERROR_NO_MEMORY && !datamodel, "a refused creation is NO_MEMORY");
        check(count.live == 0, "a refused creation keeps nothing");
    }
    ta_tinyscript_datamodel_free(NULL);
}

static void test_hibernation(void) {
    fixture f;
    bool open = fixture_open(&f, order_chart) && fixture_run(&f);
    check(open, "the order chart runs");
    if (open) {
        check(fixture_send(&f, "add", 3) && !strcmp(f.log, "A-17 5 3"), "an event changes the order");
        uint8_t blob[4096];
        ta_buffer out = {blob, sizeof blob, 0};
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_OK, "the order hibernates");
        check(ta_actor_wake(f.system, f.actor, (ta_bytes){blob, out.length}) == TA_OK, "the order wakes");
        check(fixture_send(&f, "add", 4) && !strcmp(f.log, "A-17 9 3,4"), "the order's values survive a wake");
    }
    fixture_close(&f, "the order chart leaves nothing allocated");
}

/* An event whose transition does not read _event is _event all the same: the blob holds it, and the
 * next event's code reads its own. */
static void test_unread_event(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"count\" expr=\"0\"/></datamodel>"
        "<state id=\"open\">"
        "<transition event=\"add\"><assign location=\"count\" expr=\"count + _event.data.n\"/></transition>"
        "<transition event=\"bump\"><assign location=\"count\" expr=\"count + 1\"/></transition>"
        "<transition event=\"show\"><log label=\"e\" expr=\"_event.name + ' ' + _event.data.n + ' ' + count\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the counting chart runs");
    if (open) {
        check(fixture_send(&f, "add", 3) && fixture_send(&f, "bump", 7), "events no code reads are taken");
        uint8_t blob[4096];
        ta_buffer out = {blob, sizeof blob, 0};
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_OK &&
              holds((ta_string_view){(const char *)blob, (uint32_t)out.length}, "bump"),
              "the blob holds the unread event as _event");
        check(ta_actor_wake(f.system, f.actor, (ta_bytes){blob, out.length}) == TA_OK, "the counter wakes");
        check(fixture_send(&f, "show", 5) && !strcmp(f.log, "show 5 4"), "the next event's code reads its own _event");
    }
    fixture_close(&f, "an unread event's payload goes back");
}

static void test_xml(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"receipt\"><receipt xmlns=\"urn:shop\" xmlns:t=\"urn:tax\">"
        "<line sku=\"tea\" qty=\"2\"/><line sku=\"cup\" qty=\"1\" t:rate=\"7\"/></receipt></data></datamodel>"
        "<state id=\"open\"><transition event=\"show\">"
        "<log label=\"receipt\" expr=\"receipt.documentElement.namespaceURI + ' ' + "
        "receipt.getElementsByTagName('line').length + ' ' + "
        "receipt.getElementsByTagName('line')[1].getAttribute('t:rate')\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the receipt chart runs");
    if (open) {
        check(fixture_send(&f, "show", 0) && !strcmp(f.log, "urn:shop 2 7"), "XML content is a document");
        /* A blob does not carry a document (d-session-xml-refused): the session is refused and stays
         * resident, whole, rather than woken with plain objects in its place. */
        uint8_t blob[8192];
        ta_buffer out = {blob, sizeof blob, 0};
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_ERROR_UNSUPPORTED, "a document is not stored");
        ta_string_view why = ta_tinyscript_datamodel_error(f.datamodel);
        check(holds(why, "'receipt'") && holds(why, "XML document"), "the refusal names the variable");
        check(fixture_send(&f, "show", 0) && !strcmp(f.log, "urn:shop 2 7"), "the refused receipt stays whole");
    }
    fixture_close(&f, "the receipt chart leaves nothing allocated");
}

/* A chart whose scripts use promises carries the promise driver, which needs a larger prepared
 * workspace: an async function awaits a promise another event resolves. */
static void test_promise(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"settle\" expr=\"null\"/><data id=\"receipt\" expr=\"null\"/></datamodel>"
        "<script>async function pay() { const amount = await new Promise(function (r) { settle = r; });"
        " receipt = amount + 1; return amount; }</script>"
        "<state id=\"open\"><onentry><script>pay();</script></onentry>"
        "<transition event=\"authorize\"><script>settle(_event.data.n);</script></transition>"
        "<transition event=\"show\"><log label=\"receipt\" expr=\"String(receipt)\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the payment chart attaches and runs");
    if (open) {
        check(fixture_send(&f, "authorize", 41), "the payment is authorized");
        check(fixture_send(&f, "show", 0) && !strcmp(f.log, "42"), "the awaiting function went on after the event");
    }
    fixture_close(&f, "the payment chart leaves nothing allocated");
}

static void test_refusal(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"order\" expr=\"({id: 'A-17'})\"/><data id=\"pricing\" expr=\"(items) => items * 4\"/>"
        "</datamodel><state id=\"open\"/></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the pricing chart runs");
    if (open) {
        uint8_t blob[4096];
        ta_buffer out = {blob, sizeof blob, 0};
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_ERROR_UNSUPPORTED, "a function is not stored");
        ta_string_view why = ta_tinyscript_datamodel_error(f.datamodel);
        check(holds(why, "'pricing'") && !same(why, ""), "the refusal names the variable");
    }
    fixture_close(&f, "the pricing chart leaves nothing allocated");
}

static void test_runaway(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\" initial=\"pricing\">"
        "<datamodel><data id=\"attempts\" expr=\"0\"/><data id=\"total\" expr=\"0\"/></datamodel>"
        "<state id=\"pricing\"><onentry><script>while (true) { attempts++; }</script><raise event=\"priced\"/></onentry>"
        "<transition event=\"error.execution\" target=\"review\"/><transition event=\"priced\" target=\"failed\"/></state>"
        "<state id=\"review\"><onentry><log label=\"state\" expr=\"'review ' + (attempts &gt; 0)\"/></onentry>"
        "<transition event=\"add\"><assign location=\"total\" expr=\"total + _event.data.n\"/>"
        "<log label=\"total\" expr=\"String(total)\"/></transition></state>"
        "<final id=\"failed\"/></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open && !strcmp(f.log, "review true"),
          "a runaway script fails its step with error.execution, keeping its writes, and the chart goes on");
    if (open) check(fixture_send(&f, "add", 25) && !strcmp(f.log, "25"), "the session takes its next event");
    fixture_close(&f, "the runaway chart leaves nothing allocated");
}

/* The datamodel is its sessions' host (the host protocol): an order's script stamps Date.now() into
 * its data, the system's time of day in milliseconds, and logs through console, which has no
 * answer; a request the datamodel does not serve, Math.random()'s, is the evaluation's
 * error.execution, and the session takes its next event. */
static void test_host_requests(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"order\" expr=\"({id: 'A-17', placed: 0, lot: 0})\"/></datamodel>"
        "<state id=\"open\">"
        "<transition event=\"place\"><script>console.log('placing ' + order.id); order.placed = Date.now();</script>"
        "<log label=\"placed\" expr=\"order.placed + ' ' + new Date(order.placed).toISOString()\"/></transition>"
        "<transition event=\"draw\"><script>order.lot = Math.random();</script><log label=\"lot\" expr=\"'drawn'\"/></transition>"
        "<transition event=\"error.execution\"><log label=\"error\" expr=\"'refused ' + order.lot\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the order chart runs");
    if (open) {
        ta_system_advance_time(f.system, (ta_system_time){.monotonic = 1, .wall_ns = UINT64_C(1733300000123456789)});
        check(fixture_send(&f, "place", 0) && !strcmp(f.log, "1733300000123 2024-12-04T08:13:20.123Z"),
              "Date.now() in a script is the system's time of day");
        check(fixture_send(&f, "draw", 0) && !strcmp(f.logs, "refused 0|"),
              "a request the datamodel does not serve is the evaluation's error.execution");
        check(fixture_send(&f, "place", 0) && !strcmp(f.log, "1733300000123 2024-12-04T08:13:20.123Z"),
              "the session takes its next event after a refused request");
        check(ta_tinyscript_datamodel_observe(f.datamodel)->errors == 1, "the refused request is the only datamodel error");
    }
    fixture_close(&f, "the order chart leaves nothing allocated");
}

/* A ledger reconciles 200 entries in promise jobs, far more than one call's fuel: the call's own
 * drain ends between jobs and keeps the rest queued; they run at the stable points after, each run
 * with its own fuel, in their order, and the ledger hibernates only once none is queued. */
static void test_jobs(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"reconciled\" expr=\"0\"/><data id=\"misordered\" expr=\"false\"/></datamodel>"
        "<state id=\"open\">"
        "<transition event=\"reconcile\"><script>for (let entry = 0; entry &lt; 200; entry++)"
        " Promise.resolve(entry).then(function (e) { if (e !== reconciled) misordered = true; reconciled++;"
        " let checksum = 0; for (let k = 0; k &lt; 5000; k++) checksum += k; });</script>"
        "<log label=\"reconciled\" expr=\"String(reconciled)\"/></transition>"
        "<transition event=\"status\"><log label=\"status\" expr=\"reconciled + ' ' + misordered\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the ledger chart runs");
    if (open) {
        check(fixture_send(&f, "reconcile", 0) && strcmp(f.log, "0") && strcmp(f.log, "200"),
              "the step's drains stopped at their fuel: some jobs ran, the rest stayed queued");
        uint8_t blob[4096];
        ta_buffer out = {blob, sizeof blob, 0};
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_ERROR_STATE, "the ledger stays resident while jobs are queued");
        bool settled = false;
        for (unsigned tick = 0; tick < 64 && !settled; ++tick) settled = fixture_send(&f, "status", 0) && !strcmp(f.log, "200 false");
        check(settled, "every job ran, in its order");
        out.length = 0;
        check(ta_actor_hibernate(f.system, f.actor, &out) == TA_OK, "the ledger hibernates once no job is queued");
        check(ta_actor_wake(f.system, f.actor, (ta_bytes){blob, out.length}) == TA_OK &&
              fixture_send(&f, "status", 0) && !strcmp(f.log, "200 false"), "the ledger wakes with its count");
    }
    fixture_close(&f, "the ledger chart leaves nothing allocated");
}

/* A session's global is state as a whole: a script that overwrites a built-in, defines a
 * non-enumerable property or deletes a global finds the same global after a wake. */
static void test_global_changes(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<state id=\"open\">"
        "<transition event=\"tune\"><script>globalThis.parseFloat = 'priced';"
        " Object.defineProperty(globalThis, 'currency', {value: 'EUR', enumerable: false, writable: true, configurable: true});"
        " delete globalThis.escape;</script></transition>"
        "<transition event=\"show\"><log label=\"tuned\" expr=\"parseFloat + ' ' + currency + ' ' +"
        " Object.keys(globalThis).includes('currency') + ' ' + ('escape' in globalThis)\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the tuned chart runs");
    if (open) {
        check(fixture_send(&f, "tune", 0) && fixture_send(&f, "show", 0) && !strcmp(f.log, "priced EUR false false"),
              "a script changes the global");
        uint8_t blob[8192];
        ta_buffer out = {blob, sizeof blob, 0};
        ta_status hibernated = ta_actor_hibernate(f.system, f.actor, &out);
        check(hibernated == TA_OK, "the tuned session hibernates");
        bool woke = hibernated == TA_OK && ta_actor_wake(f.system, f.actor, (ta_bytes){blob, out.length}) == TA_OK;
        check(woke, "the tuned session wakes");
        bool shown = woke && fixture_send(&f, "show", 0);
        if (shown && strcmp(f.log, "priced EUR false false")) fprintf(stderr, "  woke as [%s]\n", f.log);
        check(shown && !strcmp(f.log, "priced EUR false false"), "the changed global survives a wake");
    }
    fixture_close(&f, "the tuned chart leaves nothing allocated");
}

/* An event's data as CBOR bytes and what the probe chart logs for it. */
typedef struct {
    const char *what;
    const char *hex; /* the data's CBOR as hex digits; empty for no data */
    const char *logs;
} probe_case;

/* CBOR written as hex digits, decoded into a buffer the next call reuses: what an event's data copies. */
static ta_bytes from_hex(const char *hex) {
    static uint8_t room[128];
    size_t length = strlen(hex) / 2;
    if (length > sizeof room) length = 0;
    for (size_t i = 0; i < length; ++i) {
        unsigned byte = 0;
        sscanf(hex + 2 * i, "%2x", &byte);
        room[i] = (uint8_t)byte;
    }
    return (ta_bytes){room, length};
}

/* An expression that reads only scalars of _event (the first <log>) takes them from the event's data
 * without making _event, when the data is a flat map the realm would import; any other data makes
 * _event, and the expression reads it, or fails, exactly as it would have. The second <log> reads a
 * name the data does not hold, which resolves on Object.prototype. */
static void test_event_scalars(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<state id=\"open\">"
        "<transition event=\"read\"><log label=\"n\" expr=\"typeof _event.data.n + ' ' + String(_event.data.n) + ' ' +"
        " Object.is(_event.data.n, -0) + ' ' + _event.name + ' ' + _event.type\"/>"
        "<log label=\"inherited\" expr=\"typeof _event.data.toString\"/></transition>"
        "<transition event=\"named\"><log label=\"name\" expr=\"_event.name + ' ' + _event.type\"/></transition>"
        "<transition event=\"error.execution\"><log label=\"error\" expr=\"'error'\"/></transition>"
        "</state></scxml>";
    const probe_case cases[] = {
        {"an integer", "a1616e01", "number 1 false read external|function|"},
        {"2^53 - 1 is a Number", "a1616e1b001fffffffffffff",
         "number 9007199254740991 false read external|function|"},
        {"2^53 is a BigInt", "a1616e1b0020000000000000",
         "bigint 9007199254740992 false read external|function|"},
        {"-(2^53 - 1) is a Number", "a1616e3b001ffffffffffffe",
         "number -9007199254740991 false read external|function|"},
        {"-2^53 is a BigInt", "a1616e3b001fffffffffffff",
         "bigint -9007199254740992 false read external|function|"},
        {"a double -0", "a1616efb8000000000000000", "number 0 true read external|function|"},
        {"a single -0", "a1616efa80000000", "number 0 true read external|function|"},
        {"a half -0", "a1616ef98000", "number 0 true read external|function|"},
        {"a double 0", "a1616efb0000000000000000", "number 0 false read external|function|"},
        {"a half 1.5", "a1616ef93e00", "number 1.5 false read external|function|"},
        {"a half's smallest subnormal", "a1616ef90001",
         "number 5.960464477539063e-8 false read external|function|"},
        {"a half -65504", "a1616ef9fbff", "number -65504 false read external|function|"},
        {"a half infinity", "a1616ef97c00", "number Infinity false read external|function|"},
        {"a half NaN", "a1616ef97e00", "number NaN false read external|function|"},
        {"a single 0.1", "a1616efa3dcccccd",
         "number 0.10000000149011612 false read external|function|"},
        {"a string", "a1616e6668c3a96c6c6f", "string h\xc3\xa9llo false read external|function|"},
        {"true", "a1616ef5", "boolean true false read external|function|"},
        {"null", "a1616ef6", "object null false read external|function|"},
        {"undefined", "a1616ef7", "undefined undefined false read external|function|"},
        {"a key the data lacks", "a1616d01", "undefined undefined false read external|function|"},
        {"an empty map", "a0", "undefined undefined false read external|function|"},
        {"a nested map", "a1616ea1617801",
         "object [object Object] false read external|function|"},
        {"an array", "a1616e820102", "object 1,2 false read external|function|"},
        {"a scalar beside bytes", "a2616e0161624107", "error|"},
        {"a scalar beside a BigInt", "a2616e01616d1b0020000000000000",
         "number 1 false read external|function|"},
        {"a scalar beside an index key", "a2613005616e01", "number 1 false read external|function|"},
        {"nine fields", "a9616101616202616303616404616505616606616707616808616e09", "number 9 false read external|function|"},
        {"data that is not a map", "05", "undefined undefined false read external|function|"},
        {"no data", "", "error|"},
        {"duplicate keys", "a2616e01616e02", "error|"},
        {"a duplicate key after another", "a3616e01616d02616d03", "error|"},
        {"a sibling's head not shortest", "a2616e01616d1805", "error|"},
        {"a sibling of an unknown tag", "a2616e01616dd86301", "error|"},
        {"a sibling simple value", "a2616e01616df0", "error|"},
    };
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the probe chart runs");
    for (size_t i = 0; open && i < sizeof cases / sizeof cases[0]; ++i) {
        bool sent = fixture_send_data(&f, "read", from_hex(cases[i].hex));
        if (!sent || strcmp(f.logs, cases[i].logs))
            fprintf(stderr, "  %s: sent %d, logged [%s], expected [%s]\n", cases[i].what, sent, f.logs, cases[i].logs);
        check(sent && !strcmp(f.logs, cases[i].logs), cases[i].what);
    }
    if (open) {
        /* Core refuses text that is not UTF-8 before it reaches the datamodel. */
        ta_datamodel_binding binding = ta_tinyscript_datamodel_binding(f.datamodel);
        ta_payload refused = 0;
        check(binding.vtable->from_wire(binding.datamodel, from_hex("a2616e01616d61ff"), &refused) != TA_OK &&
              binding.vtable->from_wire(binding.datamodel, from_hex("a2616e0161c001"), &refused) != TA_OK,
              "data of malformed UTF-8 is refused before an event");
        check(fixture_send_data(&f, "named", from_hex("")) && !strcmp(f.logs, "named external|"),
              "an expression of _event.name and _event.type needs no data");
        check(fixture_send_data(&f, "named", from_hex("a2616e01616e02")) && !strcmp(f.logs, "error|"),
              "data the realm refuses fails even an expression that reads none of it");
    }
    fixture_close(&f, "the probe chart leaves nothing allocated");
}

/* Code that reaches _event or _event.data itself makes _event: it can test, list, keep or change it,
 * and an expression after it reads what it did. */
static void test_event_reached(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"saved\" expr=\"null\"/><data id=\"whole\" expr=\"null\"/>"
        "<data id=\"box\" expr=\"({_event: {name: 'boxed'}})\"/></datamodel>"
        "<state id=\"open\">"
        "<transition event=\"keep\"><assign location=\"saved\" expr=\"_event.data\"/><assign location=\"whole\" expr=\"_event\"/>"
        "<log label=\"kept\" expr=\"('n' in _event.data) + ' ' + Object.keys(_event.data).join() + ' ' +"
        " (Object.getPrototypeOf(_event.data) === Object.prototype) + ' ' + (whole.data === saved)\"/></transition>"
        "<transition event=\"show\"><log label=\"shown\" expr=\"saved.n + ' ' + whole.name + ' ' + (whole.data === saved) + ' ' +"
        " _event.data.n\"/></transition>"
        "<transition event=\"change\"><log label=\"before\" expr=\"String(_event.data.n)\"/>"
        "<log label=\"write\" expr=\"(_event.data.n = 5)\"/><log label=\"after\" expr=\"String(_event.data.n)\"/></transition>"
        "<transition event=\"error.execution\"><log label=\"error\" expr=\"'error'\"/></transition>"
        "<transition event=\"spread\"><log label=\"key\" expr=\"Object.keys(_event).length + ' ' + _event . name\"/></transition>"
        "<transition event=\"boxed\"><log label=\"boxed\" expr=\"box?._event.name + ' ' + _event.data.n\"/></transition>"
        "<transition event=\"arguments\"><log label=\"arguments\" expr=\"arguments.length + ' ' + _event.data.n\"/></transition>"
        "<transition event=\"delete\"><log label=\"delete\" expr=\"String(delete _event.data.n)\"/></transition>"
        "<transition event=\"compare\"><log label=\"same\" expr=\"String(_event.data.n == _event.data.m)\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the keeping chart runs");
    if (open) {
        check(fixture_send_data(&f, "keep", from_hex("a2616e01616d02")) &&
              !strcmp(f.logs, "true n,m true true|"), "in, Object.keys and the prototype see the made _event.data");
        check(fixture_send_data(&f, "show", from_hex("a1616e07")) && !strcmp(f.logs, "1 keep true 7|"),
              "a kept _event and its data outlive their event");
        check(fixture_send_data(&f, "change", from_hex("a1616e01")) && !strcmp(f.logs, "1|error|"),
              "a write to _event.data makes _event, which refuses it");
        check(fixture_send_data(&f, "compare", from_hex("a2616e02616d02")) && !strcmp(f.logs, "true|"),
              "the next event's fields are its own");
        check(fixture_send_data(&f, "spread", from_hex("a1616e01")) && !strcmp(f.logs, "8 spread|"),
              "_event itself has its eight fields");
        check(fixture_send_data(&f, "boxed", from_hex("a1616e01")) && !strcmp(f.logs, "boxed 1|"),
              "a property named _event is not the event's");
        check(fixture_send_data(&f, "arguments", from_hex("a1616e01")) && !strcmp(f.logs, "0 1|"),
              "an expression's arguments are none");
        check(fixture_send_data(&f, "delete", from_hex("a1616e01")) && !strcmp(f.logs, "true|"),
              "delete removes the made _event.data's field");
        check(fixture_send_data(&f, "compare", from_hex("a2616e01616df93c00")) &&
              !strcmp(f.logs, "true|"), "an equality between two fields is a read");
    }
    fixture_close(&f, "the keeping chart leaves nothing allocated");
}

/* The blocks a chart's session takes from the allocator for 32 ticks of data {"n": 1}. */
static size_t blocks_for_ticks(const char *chart) {
    fixture f;
    size_t blocks = SIZE_MAX;
    if (fixture_open(&f, chart) && fixture_run(&f) && fixture_send(&f, "tick", 1)) {
        size_t before = f.count.blocks;
        bool sent = true;
        for (unsigned i = 0; i < 32 && sent; ++i) sent = fixture_send(&f, "tick", 1);
        if (sent && fixture_send(&f, "show", 0) && !strcmp(f.log, "33")) blocks = f.count.blocks - before;
    }
    fixture_close(&f, "a ticking chart leaves nothing allocated");
    return blocks;
}

/* A tick that only reads _event.data.n makes no _event: the session takes fewer blocks than one whose
 * expression reads the same field by a computed key, which makes it. */
static void test_event_not_made(void) {
    static const char read[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"total\" expr=\"0\"/></datamodel><state id=\"open\">"
        "<transition event=\"tick\"><assign location=\"total\" expr=\"total + _event.data.n\"/></transition>"
        "<transition event=\"show\"><log label=\"total\" expr=\"String(total)\"/></transition></state></scxml>";
    static const char made[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"total\" expr=\"0\"/></datamodel><state id=\"open\">"
        "<transition event=\"tick\"><assign location=\"total\" expr=\"total + _event.data['n']\"/></transition>"
        "<transition event=\"show\"><log label=\"total\" expr=\"String(total)\"/></transition></state></scxml>";
    size_t projected = blocks_for_ticks(read), materialized = blocks_for_ticks(made);
    if (projected >= materialized) fprintf(stderr, "  blocks: read %zu, made %zu\n", projected, materialized);
    check(projected < materialized, "a tick read as scalars makes no _event");
}

/* A blob's _event: the bytes from its map of eight fields, "name" first, to the key "g" after it. */
static ta_bytes event_in(const uint8_t *blob, size_t length) {
    static const uint8_t start[] = {0xa8, 0x64, 'n', 'a', 'm', 'e'}, next[] = {0x61, 'g'};
    for (size_t at = 0; at + sizeof start <= length; ++at) {
        if (memcmp(blob + at, start, sizeof start)) continue;
        for (size_t end = at; end + sizeof next <= length; ++end)
            if (!memcmp(blob + end, next, sizeof next)) return (ta_bytes){blob + at, end - at};
    }
    return (ta_bytes){NULL, 0};
}

/* A session hibernated while its event waits stores that event as the realm would have (each case
 * names bytes of the realm's own writing); woken and hibernated again, it writes the same blob. Data
 * the realm refuses refuses the snapshot. */
static void test_pending_blob(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"count\" expr=\"0\"/></datamodel><state id=\"open\">"
        "<transition event=\"tick\"><assign location=\"count\" expr=\"count + 1\"/></transition>"
        "<transition event=\"show\"><log label=\"count\" expr=\"String(count)\"/></transition></state></scxml>";
    const probe_case cases[] = {
        {"scalars of every kind",
         "a8616e03617362c3a96166f93e00617afb80000000000000006174f56175f66178fa3dcccccd636e65673b001ffffffffffffe", "617afb8000000000000000"},
        {"a NaN with a payload and undefined", "a2616efb7ff8000000000001617af7", "616efb7ff8000000000000"},
        {"an integer as a double", "a1616efb4008000000000000", "616e03"},
        {"no data", "", "6464617461f7"},
        {"nested data", "a1616ea16178820102", "616ea16178820102"},
        {"an index key", "a2616e01613102", "a2616e01613102"},
        {"a BigInt", "a1616e1b0020000000000000", "616ec24720000000000000"},
        {"duplicate keys", "a2616e01616e02", "refused"},
    };
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the waiting chart runs");
    unsigned ticks = 0;
    for (size_t i = 0; open && i < sizeof cases / sizeof cases[0]; ++i) {
        bool sent = fixture_send_data(&f, "tick", from_hex(cases[i].hex));
        ticks += sent;
        check(sent, cases[i].what);
        static uint8_t first[8192], second[8192], state[65536];
        /* A snapshot of the resident session, its event waiting, then the session hibernated. */
        ta_buffer snapshot = {state, sizeof state, 0};
        ta_status snapped = ta_tinyscript_datamodel_snapshot(f.datamodel, &snapshot);
        ta_buffer out = {first, sizeof first, 0};
        ta_status status = ta_actor_hibernate(f.system, f.actor, &out);
        if (!strcmp(cases[i].logs, "refused")) {
            check(snapped != TA_OK, cases[i].what);
            check(status != TA_OK || ta_actor_wake(f.system, f.actor, (ta_bytes){first, out.length}) == TA_OK,
                  "a refused session stays whole");
            continue;
        }
        /* The bytes the realm writes for this data, as made _event's (the case's hex). */
        ta_bytes expected = from_hex(cases[i].logs);
        bool written = false;
        for (size_t at = 0; status == TA_OK && !written && at + expected.length <= out.length; ++at)
            written = !memcmp(first + at, expected.pointer, expected.length);
        check(written, "a waiting event's data is written as the realm writes it");
        ta_buffer again = {second, sizeof second, 0};
        bool same_blob = status == TA_OK && ta_actor_wake(f.system, f.actor, (ta_bytes){first, out.length}) == TA_OK &&
                         ta_actor_hibernate(f.system, f.actor, &again) == TA_OK && again.length == out.length &&
                         !memcmp(first, second, out.length);
        if (!same_blob) fprintf(stderr, "  %s: blob of %zu bytes, then %zu\n", cases[i].what, out.length, again.length);
        check(same_blob, cases[i].what);
        /* The snapshot taken while the event waited holds the _event the realm wrote once it was made:
         * the map from its "name" to the blob's next key, "g". */
        ta_bytes event = event_in(second, again.length);
        bool found = false;
        for (size_t at = 0; snapped == TA_OK && event.length && !found && at + event.length <= snapshot.length; ++at)
            found = !memcmp(state + at, event.pointer, event.length);
        check(found, "a snapshot writes a waiting event as the realm writes it");
        check(ta_actor_wake(f.system, f.actor, (ta_bytes){second, again.length}) == TA_OK, "the session wakes again");
    }
    char shown[16];
    snprintf(shown, sizeof shown, "%u", ticks);
    if (open) check(fixture_send(&f, "show", 0) && !strcmp(f.log, shown), "every tick counted across the wakes");
    fixture_close(&f, "the waiting chart leaves nothing allocated");
}

/* An <assign> to a chart variable named alone writes its slot: as $tsW would, past an accessor of
 * globalThis of the same name, for <data> and <foreach> items, keeping identity, counting the
 * evaluation, and leaving the variable as it was when the value throws. A variable named as one of
 * the module's own functions is that function's binding there, as $tsW writes it. */
static void test_variable_assign(void) {
    static const char chart[] =
        "<scxml xmlns=\"http://www.w3.org/2005/07/scxml\" version=\"1.0\" datamodel=\"ecmascript\">"
        "<datamodel><data id=\"count\" expr=\"0\"/><data id=\"order\" expr=\"({items: 1})\"/><data id=\"copy\" expr=\"null\"/>"
        "<data id=\"sum\" expr=\"0\"/><data id=\"literal\" expr=\"1\"/></datamodel>"
        "<script>Object.defineProperty(globalThis, 'count', {get: function () { return 99; },"
        " set: function (v) { throw new Error('intercepted'); }, configurable: true});</script>"
        "<state id=\"open\">"
        "<transition event=\"bump\"><assign location=\"count\" expr=\"count + 1\"/></transition>"
        "<transition event=\"show\"><log label=\"count\" expr=\"count + ' ' + globalThis.count\"/></transition>"
        "<transition event=\"alias\"><assign location=\"copy\" expr=\"order\"/><assign location=\"copy.items\" expr=\"7\"/>"
        "<log label=\"alias\" expr=\"(copy === order) + ' ' + order.items\"/></transition>"
        "<transition event=\"loop\"><foreach array=\"[1, 2, 3]\" item=\"line\"><assign location=\"line\" expr=\"line * 10\"/>"
        "<assign location=\"sum\" expr=\"sum + line\"/></foreach><log label=\"sum\" expr=\"String(sum)\"/></transition>"
        "<transition event=\"shadowed\"><assign location=\"literal\" expr=\"literal + 1\"/>"
        "<log label=\"shadowed\" expr=\"typeof literal\"/></transition>"
        "<transition event=\"fail\"><assign location=\"count\" expr=\"missing + 1\"/><log label=\"no\" expr=\"'unreached'\"/></transition>"
        "<transition event=\"system\"><assign location=\"_sessionid\" expr=\"1\"/><log label=\"no\" expr=\"'unreached'\"/></transition>"
        "<transition event=\"error.execution\"><log label=\"error\" expr=\"'error ' + count\"/></transition>"
        "</state></scxml>";
    fixture f;
    bool open = fixture_open(&f, chart) && fixture_run(&f);
    check(open, "the assigning chart runs");
    if (open) {
        ta_tinyscript_datamodel_observation *seen = ta_tinyscript_datamodel_observe(f.datamodel);
        seen->evaluations = 0;
        check(fixture_send(&f, "bump", 0) && seen->evaluations == 2, "an assign counts its value and its write");
        check(fixture_send(&f, "show", 0) && !strcmp(f.logs, "1 99|"), "an accessor of globalThis does not see the variable's write");
        check(fixture_send(&f, "alias", 0) && !strcmp(f.logs, "true 7|"), "an assigned object keeps its identity");
        check(fixture_send(&f, "loop", 0) && !strcmp(f.logs, "60|"), "a <foreach> item is assigned in its slot");
        check(fixture_send(&f, "shadowed", 0) && !strcmp(f.logs, "string|"),
              "a variable named as the module's own function is assigned where its name binds");
        unsigned errors = seen->errors;
        check(fixture_send(&f, "fail", 0) && !strcmp(f.logs, "error 1|") && seen->errors == errors,
              "a value that throws leaves the variable as it was");
        check(fixture_send(&f, "system", 0) && !strcmp(f.logs, "error 1|"), "a system variable is not assigned");
    }
    fixture_close(&f, "the assigning chart leaves nothing allocated");
}

int main(void) {
    test_config();
    test_hibernation();
    test_unread_event();
    test_xml();
    test_promise();
    test_refusal();
    test_runaway();
    test_host_requests();
    test_jobs();
    test_global_changes();
    test_event_scalars();
    test_event_reached();
    test_event_not_made();
    test_pending_blob();
    test_variable_assign();
    printf("%s datamodel-test: %d checks passed\n", failures ? "FAIL" : "PASS", passes);
    return failures != 0;
}
