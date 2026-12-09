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
    char log[256]; /* the last <log>'s text */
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
            if (effects[i].kind == TA_EFFECT_LOG)
                snprintf(f->log, sizeof f->log, "%.*s", (int)effects[i].event.length, effects[i].event.pointer);
        ta_system_effects_ack(f->system, n);
        if (result.status == TA_RUN_IDLE) return true;
        if (result.status == TA_RUN_FAULT) return false;
    }
    return false;
}

/* An event with CBOR data {"n": n}, made a payload by the datamodel. */
static bool fixture_send(fixture *f, const char *name, uint64_t n) {
    f->log[0] = 0;
    uint8_t bytes[16];
    ta_cbor_writer writer;
    ta_cbor_writer_init(&writer, (ta_buffer){bytes, sizeof bytes, 0}, NULL);
    ta_cbor_write_map(&writer, 1);
    ta_cbor_write_text(&writer, ta_string("n"));
    ta_cbor_write_uint(&writer, n);
    ta_bytes data;
    ta_payload payload = 0;
    ta_datamodel_binding binding = ta_tinyscript_datamodel_binding(f->datamodel);
    if (ta_cbor_writer_bytes(&writer, &data) != TA_OK ||
        binding.vtable->from_wire(binding.datamodel, data, &payload) != TA_OK)
        return false;
    ta_event_in event = {.size = sizeof event, .target = f->actor, .name = ta_string(name), .data = payload};
    return ta_system_send(f->system, &event) == TA_OK && fixture_run(f);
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

int main(void) {
    test_config();
    test_hibernation();
    test_unread_event();
    test_xml();
    test_promise();
    test_refusal();
    test_runaway();
    test_jobs();
    test_global_changes();
    printf("%s datamodel-test: %d checks passed\n", failures ? "FAIL" : "PASS", passes);
    return failures != 0;
}
