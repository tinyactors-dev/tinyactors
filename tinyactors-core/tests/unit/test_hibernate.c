/* Hibernation: the host unloads idle actors (ta_actor_hibernate -> blob) and
 * brings them back when the system asks (TA_EFFECT_WAKE -> ta_actor_wake). */
#include "../harness/harness.h"
#include "system/system_internal.h"
#include "../support/system_util.h"
#include <tinyactors/datamodel_ecmascript.h>
#include "../support/payload_text.h"
#include "quickjs.h"

/* Run until idle; record which actors asked to be woken. */
static uint32_t wakes[64];
static int wakes_seen;
static int changed_seen; /* TA_EFFECT_CHANGED (ta_actor_watch) */

static void drain_all(test_system *t) {
    const ta_effect *effect;
    uint32_t n = ta_system_effects(t->system, &effect);
    for (uint32_t i = 0; i < n; i++) {
        if (effect[i].kind == TA_EFFECT_WAKE && wakes_seen < 64)
            wakes[wakes_seen++] = effect[i].actor;
        if (effect[i].kind == TA_EFFECT_LOG) tsys_drain_one(t, &effect[i]);
        if (effect[i].kind == TA_EFFECT_CHANGED) changed_seen++;
        if (effect[i].kind < 8) t->effect_count[effect[i].kind]++;
    }
    ta_system_effects_ack(t->system, n);
}

static uint32_t run_all(test_system *t) {
    ta_run result;
    result.status = TA_RUN_IDLE;
    for (int i = 0; i < 50; i++) {
        result = ta_system_run(t->system, 100000);
        drain_all(t);
        if (result.status == TA_RUN_IDLE) break;
    }
    return result.status;
}

static unsigned char blob[1 << 16];

static size_t hibernate(test_system *t, uint32_t actor, ta_status *status) {
    ta_buffer out = {blob, sizeof blob, 0};
    *status = ta_actor_hibernate(t->system, actor, &out);
    return out.length;
}

static ta_chart_stats chart_stats(ta_system *system) {
    ta_chart_stats out;
    out.size = sizeof out;
    CHECK_EQUAL(ta_system_chart_stats_get(system, 0, &out), TA_OK);
    return out;
}

static ta_system_stats stats(ta_system *system) {
    ta_system_stats stats_now;
    stats_now.size = sizeof stats_now;
    ta_system_stats_get(system, &stats_now);
    return stats_now;
}

#define NULLSC(body)                                                                               \
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' datamodel='null' " body "</scxml>"

static void test_roundtrip_and_single_wake(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='a'><state id='a'><transition event='go' target='b'/></state>"
                           "<state id='b'><transition event='ping'><log expr=\"'pong'\"/>"
                           "</transition><transition event='tick' target='c'/></state>"
                           "<state id='c'><onentry><log expr=\"'in c'\"/></onentry></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    CHECK_EQUAL(tsys_send(&t, a, "go", NULL), TA_OK);
    run_all(&t);
    CHECK(strcmp(tsys_config(&t, a), "b") == 0);
    uint32_t pages_before = stats(t.system).slab_pages;

    ta_buffer small = {blob, 8, 0};
    CHECK_EQUAL(ta_actor_hibernate(t.system, a, &small), TA_ERROR_NO_MEMORY); /* too small */
    size_t need = small.length;
    CHECK(need > 8);
    ta_status status;
    size_t length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(length, need);
    ta_system_stats stats_now = stats(t.system);
    CHECK_EQUAL(stats_now.hibernated, 1);
    CHECK_EQUAL(stats_now.hibernations, 1);
    CHECK(chart_stats(t.system).actors == 1 && chart_stats(t.system).hibernated == 1);
    CHECK(stats_now.slab_pages <= pages_before);
    ta_actor_info info;
    info.size = sizeof info;
    CHECK_EQUAL(ta_actor_info_get(t.system, a, &info), TA_OK);
    CHECK_EQUAL(info.state, TA_ACTOR_HIBERNATED);
    CHECK(strcmp(tsys_config(&t, a), "") == 0); /* the configuration is in the blob */
    CHECK_EQUAL(ta_actor_hibernate(t.system, a, &(ta_buffer){blob, sizeof blob, 0}),
                TA_ERROR_STATE);

    /* events wait in the mailbox; one wake request however many arrive */
    wakes_seen = 0;
    CHECK_EQUAL(tsys_send(&t, a, "ping", NULL), TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "ping", NULL), TA_OK);
    run_all(&t);
    CHECK_EQUAL(wakes_seen, 1);
    CHECK(wakes_seen == 1 && wakes[0] == a);
    CHECK(strcmp(t.log, "") == 0);
    CHECK_EQUAL(stats(t.system).wakes_pending, 1);

    /* a blob for someone else is refused */
    unsigned char bad[1 << 10];
    memcpy(bad, blob, length < sizeof bad ? length : sizeof bad);
    bad[32] ^= 1; /* serial */
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){bad, length}), TA_ERROR_INVALID);
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, 10}), TA_ERROR_INVALID);

    /* relocation keeps the hibernated actor (and its mailbox) */
    ta_system_config config = t.system->config;
    config.max_actors *= 2;
    size_t nl;
    CHECK_EQUAL(ta_system_layout(&t.image, &config, &nl), TA_OK);
    void *nm = malloc(nl);
    ta_system *new_system = t.system;
    CHECK_EQUAL(ta_system_relocate(&new_system, (ta_memory){nm, nl}, &config), TA_OK);
    free(t.memory);
    t.memory = nm;
    t.system = new_system;

    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}), TA_OK);
    stats_now = stats(t.system);
    CHECK(stats_now.hibernated == 0 && stats_now.wakes == 1 && stats_now.wakes_pending == 0);
    /* the per-chart gauges moved with the relocation and the wake */
    CHECK(chart_stats(t.system).actors == 1 && chart_stats(t.system).hibernated == 0);
    run_all(&t);
    CHECK(strcmp(t.log, "pong;pong;") == 0);
    CHECK(strcmp(tsys_config(&t, a), "b") == 0);
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}),
                TA_ERROR_STATE); /* not hibernated */

    /* again, and woken proactively by the host (no request was needed) */
    hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}), TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "tick", NULL), TA_OK);
    run_all(&t);
    CHECK(strcmp(tsys_config(&t, a), "c") == 0);
    CHECK(strstr(t.log, "in c;") != NULL);
    /* finalizing with a hibernated actor and a pending wake leaks nothing */
    hibernate(&t, a, &status);
    CHECK_EQUAL(tsys_send(&t, a, "ping", NULL), TA_OK);
    tsys_free(&t);
}

/* A watch ends when the actor hibernates: waking it does not bring back a
 * watch its embedder may have dropped meanwhile; the embedder watches it
 * again before its next run if it still wants to. */
static void test_watch_ends_with_hibernation(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='a'><state id='a'><transition event='ping'>"
                           "<log expr=\"'pong'\"/></transition></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    changed_seen = 0;
    CHECK_EQUAL(ta_actor_watch(t.system, a, 1), TA_OK);
    ta_status status;
    size_t length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(ta_actor_watch(t.system, a, 1), TA_ERROR_STALE); /* hibernated */
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}), TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "ping", NULL), TA_OK);
    run_all(&t);
    CHECK_EQUAL(changed_seen, 0); /* the watch did not survive */
    CHECK_EQUAL(ta_actor_watch(t.system, a, 1), TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "ping", NULL), TA_OK);
    run_all(&t);
    CHECK_EQUAL(changed_seen, 1); /* watched again */
    tsys_free(&t);
}

static void test_timer_wakes_actor(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='w'><state id='w'><onentry><send event='t' delay='50ms'/>"
                           "</onentry><transition event='t' target='fired'/></state>"
                           "<state id='fired'><onentry><log expr=\"'fired'\"/></onentry></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    ta_status status;
    size_t length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK); /* a pending delayed send stays resident */
    wakes_seen = 0;
    ta_system_advance_time(t.system, (ta_system_time){100, 0});
    run_all(&t);
    CHECK_EQUAL(wakes_seen, 1);
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}), TA_OK);
    run_all(&t);
    CHECK(strcmp(t.log, "fired;") == 0);
    tsys_free(&t);
}

/* Parents with invoked children stay resident; a hibernated child that gets
 * cancelled (or terminated) is woken first so it can exit normally. */
static void test_children_cancel_terminate(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='p'><state id='p'><invoke id='kid'><content><scxml "
                           "xmlns='http://www.w3.org/2005/07/scxml' datamodel='null' "
                           "initial='k'><state id='k'/></scxml></content></invoke>"
                           "<transition event='stop' target='q'/></state><state id='q'>"
                           "<transition event='done.invoke.kid'><log expr=\"'unexpected'\"/>"
                           "</transition></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t p = tsys_actor(&t, "main.scxml");
    run_all(&t);
    CHECK_EQUAL(stats(t.system).actors, 2);
    ta_status status;
    hibernate(&t, p, &status);
    CHECK_EQUAL(status, TA_ERROR_STATE); /* children read the parent's invoke slots */
    uint32_t kid = 0;
    for (uint32_t i = 0; i < t.system->actors.high_water_mark && !kid; i++)
        if (ta_pool_live(&t.system->actors, i) && ta_actor_at(t.system, i)->parent)
            kid = ta_pool_handle(&t.system->actors, i);
    CHECK(kid != 0);
    size_t length = hibernate(&t, kid, &status);
    CHECK_EQUAL(status, TA_OK);
    wakes_seen = 0;
    CHECK_EQUAL(tsys_send(&t, p, "stop", NULL), TA_OK); /* exits the invoking state */
    run_all(&t);
    CHECK_EQUAL(wakes_seen, 1);
    CHECK(wakes_seen == 1 && wakes[0] == kid);
    CHECK_EQUAL(stats(t.system).actors, 2); /* still waiting for its blob */
    CHECK_EQUAL(ta_actor_wake(t.system, kid, (ta_bytes){blob, length}), TA_OK);
    run_all(&t);
    CHECK_EQUAL(stats(t.system).actors, 1);
    CHECK(strcmp(t.log, "") == 0); /* cancelled: no done.invoke */

    /* host terminate of a hibernated actor */
    length = hibernate(&t, p, &status);
    CHECK_EQUAL(status, TA_OK);
    wakes_seen = 0;
    CHECK_EQUAL(ta_system_terminate(t.system, p), TA_OK);
    run_all(&t);
    CHECK_EQUAL(wakes_seen, 1);
    CHECK_EQUAL(ta_actor_wake(t.system, p, (ta_bytes){blob, length}), TA_OK);
    run_all(&t);
    CHECK_EQUAL(stats(t.system).actors, 0);
    tsys_free(&t);
}

/* error.communication reported while hibernated is internal: it is handled
 * before external events that were already waiting. */
static void test_error_communication_order(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='s'><state id='s'><transition event='error.communication'>"
                           "<log expr=\"'err'\"/></transition><transition event='ext'>"
                           "<log expr=\"'ext'\"/></transition></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    ta_status status;
    size_t length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "ext", NULL), TA_OK);
    ta_event_in event;
    memset(&event, 0, sizeof event);
    event.size = sizeof event;
    event.target = a;
    event.flags = TA_EVENT_IN_ERROR_COMMUNICATION;
    event.sendid = (ta_string_view){"s1", 2};
    CHECK_EQUAL(ta_system_send(t.system, &event), TA_OK);
    run_all(&t);
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){blob, length}), TA_OK);
    run_all(&t);
    CHECK(strcmp(t.log, "err;ext;") == 0);
    tsys_free(&t);
}

static void test_cold_sweep(void) {
    test_system t;
    CHECK(tsys_init(&t, NULLSC("initial='s'><state id='s'><transition event='x'/></state>"), NULL,
                    NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t ids[10];
    ids[0] = tsys_actor(&t, "main.scxml");
    for (int i = 1; i < 10; i++)
        CHECK_EQUAL(
            ta_system_spawn(t.system,
                            &(ta_spawn){0, 0, (ta_string_view){"", 0}, 0, (ta_string_view){0, 0}},
                            &ids[i]),
            TA_OK);
    run_all(&t);
    uint32_t out[16];
    ta_sweep sweep = {0, 64};
    ta_uint32_array cold = {out, 16};
    CHECK_EQUAL(ta_system_cold_actors(t.system, &sweep, cold), 0); /* all just ran */
    CHECK_EQUAL(ta_system_cold_actors(t.system, &sweep, cold), 10);
    CHECK_EQUAL(tsys_send(&t, ids[3], "x", NULL), TA_OK);
    run_all(&t);
    uint32_t n = ta_system_cold_actors(t.system, &sweep, cold);
    CHECK_EQUAL(n, 9);
    for (uint32_t i = 0; i < n; i++)
        CHECK(out[i] != ids[3]);
    /* bounded scan: max_scan slots, the cursor carries on */
    sweep = (ta_sweep){0, 4};
    CHECK_EQUAL(ta_system_cold_actors(t.system, &sweep, cold), 4);
    CHECK_EQUAL(sweep.cursor, 4);
    sweep.max_scan = 64;
    CHECK_EQUAL(ta_system_cold_actors(t.system, &sweep, (ta_uint32_array){out, 2}),
                2); /* capacity */
    tsys_free(&t);
}

/* ---- ECMAScript: data, _event and system variables survive ---- */

typedef struct ecmascript_test {
    test_system test_system; /* reuses the image/memory fields; datamodel = ECMAScript */
    ta_datamodel_ecmascript *ecmascript;
} ecmascript_test;

static int ecmascript_open_with(ecmascript_test *x, const char *chart,
                                const ta_system_config *given) {
    memset(x, 0, sizeof *x);
    test_system *t = &x->test_system;
    t->bytes = compile_chart("es.scxml", chart, NULL, &t->length, 0);
    if (!t->bytes || ta_image_open((ta_bytes){t->bytes, t->length}, &t->image) != TA_OK) return 0;
    x->ecmascript = ta_datamodel_ecmascript_new(NULL);
    t->binding = ta_datamodel_ecmascript_binding(x->ecmascript);
    ta_system_config config = given ? *given : test_system_config();
    if (ta_system_layout(&t->image, &config, &t->memory_length) != TA_OK) return 0;
    t->memory = malloc(t->memory_length);
    return ta_system_init(
               &(ta_system_setup){
                   {t->memory, t->memory_length}, &t->image, &config, &t->binding, 1, 0, NULL},
               &t->system) == TA_OK &&
           ta_system_boot(t->system) == TA_OK;
}

static int ecmascript_open(ecmascript_test *x, const char *chart) {
    return ecmascript_open_with(x, chart, NULL);
}

static const char *ecmascript_eval(ecmascript_test *x, uint32_t actor, const char *expression) {
    static char buffer[512];
    uint32_t index = ta_system_resolve_actor(x->test_system.system, actor);
    if (index == TA_NIL || ta_actor_at(x->test_system.system, index)->state == TA_ACTOR_HIBERNATED)
        return "<n/a>";
    uint64_t instance =
        ta_actor_instance(x->test_system.system, ta_actor_at(x->test_system.system, index))
            ->datamodel;
    if (eval_text(
            x->ecmascript, instance, (ta_string_view){expression, (uint32_t)strlen(expression)},
            buffer, sizeof buffer) == (size_t)-1)
        return "<error>";
    return buffer;
}

static void ecmascript_close(ecmascript_test *x) {
    ta_system_deinit(x->test_system.system);
    ta_datamodel_ecmascript_free(x->ecmascript);
    free(x->test_system.memory);
    free(x->test_system.bytes);
}

#define ESSC(body)                                                                                 \
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' datamodel='ecmascript' " body "</scxml>"

static int64_t js_malloc_size(ta_datamodel_ecmascript *ecmascript) {
    JSRuntime *rt = (JSRuntime *)ta_datamodel_ecmascript_js_runtime(ecmascript);
    JS_RunGC(rt);
    JSMemoryUsage mu;
    JS_ComputeMemoryUsage(rt, &mu);
    return mu.malloc_size;
}

/* An event names its sender by session, not by the pool handle it was sent
 * from. While `paid` waits in a hibernated ledger's mailbox, the payment that
 * sent it ends and a checkout (the same chart here) takes its exact handle.
 * The ledger's _event.origin is still the payment's session, so its receipt
 * is error.communication, never the checkout's. */
static void test_origin_outlives_its_sender(void) {
    ecmascript_test x;
    CHECK(ecmascript_open(
        &x, ESSC("initial='w'><state id='w'>"
                 "<transition event='pay'><send event='paid' targetexpr='_event.data.to'/></transition>"
                 "<transition event='paid'><log label='paid' expr='_event.origin'/>"
                 "<send event='receipt' targetexpr='_event.origin'/></transition>"
                 "<transition event='receipt'><log label='receipt' expr='_sessionid'/></transition>"
                 "<transition event='error.communication'><log label='ledger' expr='_event.name'/>"
                 "</transition></state>")));
    test_system *t = &x.test_system;
    uint32_t ledger = ta_system_actor_by_name(t->system, (ta_string_view){"es.scxml", 8});
    uint32_t payment = 0, checkout = 0;
    CHECK_EQUAL(ta_system_spawn(t->system, &(ta_spawn){0, 0, {0, 0}, 0, {0, 0}}, &payment), TA_OK);
    run_all(t);
    ta_actor_info info;
    info.size = sizeof info;
    CHECK_EQUAL(ta_actor_info_get(t->system, ledger, &info), TA_OK);
    uint64_t ledger_session = info.serial;
    CHECK_EQUAL(ta_actor_info_get(t->system, payment, &info), TA_OK);
    uint64_t payment_session = info.serial;
    ta_status status;
    size_t length = hibernate(t, ledger, &status);
    CHECK_EQUAL(status, TA_OK);
    char data[64], expected[128];
    snprintf(data, sizeof data, "{\"to\": \"#_scxml_%llu\"}", (unsigned long long)ledger_session);
    ta_event_in event;
    memset(&event, 0, sizeof event);
    event.size = sizeof event;
    event.target = payment;
    event.name = (ta_string_view){"pay", 3};
    event.data = ta_datamodel_ecmascript_payload_eval(x.ecmascript, 0,
                                                      (ta_string_view){data, (uint32_t)strlen(data)});
    CHECK_EQUAL(ta_system_send(t->system, &event), TA_OK);
    run_all(t); /* `paid` waits in the ledger's mailbox */
    CHECK_EQUAL(ta_system_terminate(t->system, payment), TA_OK);
    run_all(t);
    for (int i = 0; i < 200 && checkout != payment; i++) {
        if (checkout) {
            CHECK_EQUAL(ta_system_terminate(t->system, checkout), TA_OK);
            run_all(t);
        }
        CHECK_EQUAL(ta_system_spawn(t->system, &(ta_spawn){0, 0, {0, 0}, 0, {0, 0}}, &checkout), TA_OK);
        run_all(t);
    }
    CHECK_EQUAL(checkout, payment); /* the generation wrapped: the same handle, another actor */
    t->log[0] = 0;
    CHECK_EQUAL(ta_actor_wake(t->system, ledger, (ta_bytes){blob, length}), TA_OK);
    run_all(t);
    snprintf(expected, sizeof expected, "paid=#_scxml_%llu;ledger=error.communication;",
             (unsigned long long)payment_session);
    CHECK(strcmp(t->log, expected) == 0);
    ecmascript_close(&x);
}

static void test_ecmascript_state_survives(void) {
    ecmascript_test x;
    CHECK(ecmascript_open(
        &x, ESSC("initial='a'><datamodel><data id='ids' expr='[1, 2]'/>"
                 "<data id='m' expr='new Map([[\"k\", {deep: [7]}]])'/>"
                 "<data id='cyc' expr='(function () { const o = {}; o.self = o; "
                 "return o; })()'/></datamodel>"
                 "<state id='a'><transition event='add'>"
                 "<assign location='ids' expr='ids.concat([_event.data.v])'/>"
                 "</transition><transition event='show'><log label='show' "
                 "expr='ids.join(\",\") + \"|\" + m.get(\"k\").deep[0] + \"|\" + "
                 "(cyc.self === cyc) + \"|\" + _event.name'/></transition></state>")));
    test_system *t = &x.test_system;
    uint32_t a = ta_system_actor_by_name(t->system, (ta_string_view){"es.scxml", 8});
    run_all(t);
    ta_event_in event;
    memset(&event, 0, sizeof event);
    event.size = sizeof event;
    event.target = a;
    event.name = (ta_string_view){"add", 3};
    event.data =
        ta_datamodel_ecmascript_payload_eval(x.ecmascript, 0, (ta_string_view){"{\"v\": 3}", 8});
    CHECK_EQUAL(ta_system_send(t->system, &event), TA_OK);
    run_all(t);
    char sid[64];
    snprintf(sid, sizeof sid, "%s", ecmascript_eval(&x, a, "_sessionid"));
    int64_t before = js_malloc_size(x.ecmascript);
    ta_status status;
    size_t length = hibernate(t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    /* the scope and its values are freed (QuickJS keeps its arenas, so the
     * datamodel's malloc-level heap_bytes only shrinks in arena steps) */
    CHECK(js_malloc_size(x.ecmascript) < before - 1000);
    CHECK_EQUAL(ta_actor_wake(t->system, a, (ta_bytes){blob, length}), TA_OK);
    /* the same _event (still "add"), data, and system variables */
    CHECK(strcmp(ecmascript_eval(&x, a, "_event.name + ':' + _event.data.v"), "\"add:3\"") == 0);
    CHECK(strcmp(ecmascript_eval(&x, a, "_sessionid"), sid) == 0);
    CHECK(strcmp(ecmascript_eval(&x, a, "typeof _ioprocessors.scxml.location"), "\"string\"") == 0);
    event.name = (ta_string_view){"show", 4};
    event.data = 0;
    CHECK_EQUAL(ta_system_send(t->system, &event), TA_OK);
    run_all(t);
    CHECK(strcmp(t->log, "show=1,2,3|7|true|show;") == 0);
    if (strcmp(t->log, "show=1,2,3|7|true|show;")) fprintf(stderr, "  log: %s\n", t->log);
    /* read-only system variables stay read-only after a wake */
    CHECK(strcmp(ecmascript_eval(&x, a, "(_sessionid = 1, typeof _sessionid)"), "\"string\"") == 0);
    ecmascript_close(&x);
}

static void test_ecmascript_unsupported(void) {
    ecmascript_test x;
    /* a function in the data cannot be written */
    CHECK(ecmascript_open(&x,
                          ESSC("initial='a'><datamodel><data id='f' expr='(function () { return 1; "
                               "})'/></datamodel><state id='a'/>")));
    uint32_t a = ta_system_actor_by_name(x.test_system.system, (ta_string_view){"es.scxml", 8});
    run_all(&x.test_system);
    ta_status status;
    hibernate(&x.test_system, a, &status);
    CHECK_EQUAL(status, TA_ERROR_UNSUPPORTED);
    CHECK(strstr(ta_datamodel_ecmascript_last_error(x.ecmascript), "variable 'f'") != NULL);
    CHECK(strcmp(ecmascript_eval(&x, a, "f()"), "1") == 0); /* untouched */
    ecmascript_close(&x);
    /* isolated sessions (scripts declaring globals) are stored too */
    CHECK(ecmascript_open(
        &x, ESSC("initial='a'><script>var g = 1; function inc() { return ++g; }</script>"
                 "<state id='a'/>")));
    a = ta_system_actor_by_name(x.test_system.system, (ta_string_view){"es.scxml", 8});
    run_all(&x.test_system);
    size_t length = hibernate(&x.test_system, a, &status);
    CHECK_EQUAL(status, TA_OK);
    if (status != TA_OK)
        fprintf(stderr, "  %s\n", ta_datamodel_ecmascript_last_error(x.ecmascript));
    CHECK_EQUAL(ta_actor_wake(x.test_system.system, a, (ta_bytes){blob, length}), TA_OK);
    CHECK(strcmp(ecmascript_eval(&x, a, "inc()"), "2") == 0);
    ecmascript_close(&x);
}

/* ---- the index of names ---- */

static uint32_t spawn_named(test_system *t, const char *name) {
    ta_spawn spawn;
    memset(&spawn, 0, sizeof spawn);
    spawn.name = (ta_string_view){name, (uint32_t)strlen(name)};
    uint32_t actor = 0;
    CHECK_EQUAL(ta_system_spawn(t->system, &spawn, &actor), TA_OK);
    return actor;
}

static uint32_t by_name(test_system *t, const char *name) {
    return ta_system_actor_by_name(t->system, (ta_string_view){name, (uint32_t)strlen(name)});
}

/* The longest run of occupied slots in the index: a lookup probes at most
 * that many, whatever the population. */
static uint32_t longest_cluster(const ta_system *system) {
    const uint32_t *names = SYSTEM_POINTER(system, names_relative, const uint32_t);
    uint32_t longest = 0, run = 0;
    for (uint32_t i = 0; i < 2 * system->name_capacity; i++) {
        run = names[i & (system->name_capacity - 1)] == TA_NIL ? 0 : run + 1;
        if (run > longest) longest = run;
    }
    return longest;
}

#define NAMED 2000u

/* ta_system_actor_by_name answers from an index of names, not by walking
 * the actors: each distinct name has one slot, holding its oldest live
 * actor, so a lookup costs a hash and a few probes. The answer is the
 * oldest live actor of the name (hibernated ones count), across
 * terminations, hibernation, relocation and a snapshot. */
static void test_names_index(void) {
    test_system t;
    ta_system_config config = test_system_config();
    config.max_actors = 4096;
    config.max_events = 4096;
    CHECK(tsys_init(&t,
                    NULLSC("initial='a'><state id='a'><transition event='quit' target='end'/>"
                           "</state><final id='end'/>"),
                    NULL, &config));
    static uint32_t named[NAMED];
    char text[32];
    uint32_t first = spawn_named(&t, ""); /* the chart's name */
    for (uint32_t i = 0; i < NAMED; i++) {
        snprintf(text, sizeof text, "a%u", i);
        named[i] = spawn_named(&t, text);
    }
    uint32_t second = spawn_named(&t, "main.scxml"); /* the chart's name, given */
    uint32_t dup[3] = {spawn_named(&t, "dup"), spawn_named(&t, "dup"), spawn_named(&t, "dup")};
    run_all(&t);
    CHECK_EQUAL(t.system->name_count, NAMED + 2);
    CHECK(longest_cluster(t.system) <= 64); /* load 2002/8192 */
    for (uint32_t i = 0; i < NAMED; i++) {
        snprintf(text, sizeof text, "a%u", i);
        CHECK_EQUAL(by_name(&t, text), named[i]);
    }
    CHECK_EQUAL(by_name(&t, "main.scxml"), first); /* the oldest */
    CHECK_EQUAL(by_name(&t, "dup"), dup[0]);
    CHECK_EQUAL(by_name(&t, "nobody"), 0u);
    CHECK_EQUAL(by_name(&t, ""), 0u);
    /* the oldest ends: the next oldest answers; the middle one ends: the order stays */
    CHECK_EQUAL(ta_system_terminate(t.system, first), TA_OK);
    CHECK_EQUAL(ta_system_terminate(t.system, dup[1]), TA_OK);
    /* every other named actor ends: the slots left behind are filled by
     * moving the later ones of their clusters back, so each is still found */
    for (uint32_t i = 0; i < NAMED; i += 2)
        CHECK_EQUAL(ta_system_terminate(t.system, named[i]), TA_OK);
    run_all(&t);
    CHECK_EQUAL(t.system->name_count, NAMED / 2 + 2);
    CHECK_EQUAL(by_name(&t, "main.scxml"), second);
    CHECK_EQUAL(by_name(&t, "dup"), dup[0]);
    for (uint32_t i = 0; i < NAMED; i++) {
        snprintf(text, sizeof text, "a%u", i);
        CHECK_EQUAL(by_name(&t, text), i % 2 ? named[i] : 0u);
    }
    /* a hibernated actor keeps its name */
    ta_status status;
    size_t blob_length = hibernate(&t, dup[0], &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(by_name(&t, "dup"), dup[0]);
    CHECK_EQUAL(ta_system_terminate(t.system, dup[0]), TA_OK); /* applied at its wake */
    run_all(&t);
    /* the index and the rings move with the region, to a larger index */
    ta_system_config big = config;
    big.max_actors = 3 * config.max_actors;
    size_t need;
    CHECK_EQUAL(ta_system_layout(&t.image, &big, &need), TA_OK);
    void *memory = malloc(need);
    ta_system *moved = t.system;
    CHECK_EQUAL(ta_system_relocate(&moved, (ta_memory){memory, need}, &big), TA_OK);
    free(t.memory);
    t.memory = memory;
    t.system = moved;
    CHECK(t.system->name_capacity > 8192u);
    CHECK_EQUAL(by_name(&t, "dup"), dup[0]); /* hibernated, terminated when woken */
    CHECK_EQUAL(by_name(&t, "main.scxml"), second);
    for (uint32_t i = 1; i < NAMED; i += 2) {
        snprintf(text, sizeof text, "a%u", i);
        CHECK_EQUAL(by_name(&t, text), named[i]);
    }
    uint32_t dup3 = spawn_named(&t, "dup");
    CHECK_EQUAL(ta_actor_wake(t.system, dup[0], (ta_bytes){blob, blob_length}), TA_OK);
    run_all(&t);
    CHECK_EQUAL(by_name(&t, "dup"), dup[2]); /* dup[0] ended at its wake; dup[2] came before dup3 */
    CHECK_EQUAL(ta_system_terminate(t.system, dup[2]), TA_OK);
    run_all(&t);
    CHECK_EQUAL(by_name(&t, "dup"), dup3);
    /* a snapshot holds the index as it is */
    ta_buffer out = {NULL, 0, 0};
    CHECK_EQUAL(ta_system_snapshot(t.system, &out), TA_ERROR_NO_MEMORY);
    void *snap = malloc(out.length);
    out = (ta_buffer){snap, out.length, 0};
    CHECK_EQUAL(ta_system_snapshot(t.system, &out), TA_OK);
    void *memory2 = malloc(out.length);
    ta_system *restored;
    CHECK_EQUAL(ta_system_restore(&(ta_system_setup){{memory2, out.length}, &t.image, NULL,
                                                      &t.binding, 1, 0, NULL},
                                  (ta_bytes){snap, out.length}, &restored),
                TA_OK);
    CHECK_EQUAL(ta_system_actor_by_name(restored, (ta_string_view){"dup", 3}), dup3);
    CHECK_EQUAL(ta_system_actor_by_name(restored, (ta_string_view){"a1999", 5}), named[1999]);
    free(memory2); /* its datamodel handles alias the original's: no deinit */
    free(snap);
    tsys_free(&t);
}

/* ---- a stable point is checked against the actor's own requests ---- */

#define SERVICES 200u

/* Whether an actor is at a stable point counts only its own requests (a
 * pending fetch, a parked spawn: neither is in an invoke slot), whatever
 * the other actors hold: each actor's links count the requests it made, set
 * where a request is made and ended, so hibernation reads one word instead
 * of walking every request. */
static void test_stable_point_counts_own_requests(void) {
    ta_system_config config = test_system_config();
    config.max_actors = 512;
    config.max_requests = 512;
    config.outbox = 512;
    config.max_events = 2048;
    ecmascript_test x;
    CHECK(ecmascript_open_with(
        &x,
        ESSC("initial='idle'><state id='idle'><transition event='fetch' target='f'/>"
             "<transition event='serve' target='s'/></state>"
             "<state id='f'><invoke id='dyn' srcexpr=\"'other.scxml'\"/>"
             "<transition event='error.execution' target='idle'/></state>"
             "<state id='s'><invoke id='svc' type='http://example.com/svc' src='svc://x'/>"
             "<transition event='stop' target='idle'/></state>"),
        &config));
    test_system *t = &x.test_system;
    uint32_t quiet = ta_system_actor_by_name(t->system, (ta_string_view){"es.scxml", 8});
    static uint32_t served[SERVICES];
    for (uint32_t i = 0; i < SERVICES; i++) {
        ta_spawn spawn;
        memset(&spawn, 0, sizeof spawn);
        CHECK_EQUAL(ta_system_spawn(t->system, &spawn, &served[i]), TA_OK);
    }
    ta_spawn spawn;
    memset(&spawn, 0, sizeof spawn);
    uint32_t fetcher;
    CHECK_EQUAL(ta_system_spawn(t->system, &spawn, &fetcher), TA_OK);
    run_all(t);
    for (uint32_t i = 0; i < SERVICES; i++)
        CHECK_EQUAL(tsys_send(t, served[i], "serve", NULL), TA_OK);
    CHECK_EQUAL(tsys_send(t, fetcher, "fetch", NULL), TA_OK);
    ta_system_run(t->system, 1000000);
    const ta_effect *effect;
    uint32_t n = ta_system_effects(t->system, &effect), request = 0;
    for (uint32_t i = 0; i < n; i++)
        if (effect[i].kind == TA_EFFECT_REQUEST) request = effect[i].token;
    CHECK(request != 0);
    ta_system_effects_ack(t->system, n);
    CHECK_EQUAL(t->system->requests.used, SERVICES + 1);
    uint32_t index = ta_system_resolve_actor(t->system, fetcher);
    CHECK_EQUAL(ta_system_actor_requests(t->system, index), 1u); /* the pending fetch */
    for (uint32_t i = 0; i < SERVICES; i++)
        CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, served[i])),
                    1u);
    CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, quiet)), 0u);
    /* the quiet actor hibernates, with 201 requests of others live */
    ta_status status;
    size_t length = hibernate(t, quiet, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(ta_actor_wake(t->system, quiet, (ta_bytes){blob, length}), TA_OK);
    /* the fetcher is idle and stable, but its fetch will write into it */
    hibernate(t, fetcher, &status);
    CHECK_EQUAL(status, TA_ERROR_STATE);
    /* a running service does not hold it (docs/adr/0019): its request stays */
    length = hibernate(t, served[0], &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(t->system->requests.used, SERVICES + 1);
    /* a wake checks that each slot of the blob names a service of the actor */
    ta_request *service = NULL;
    for (uint32_t i = 0; i < t->system->requests.high_water_mark && !service; i++) {
        ta_request *r = (ta_request *)ta_pool_at(&t->system->requests, i);
        if (ta_pool_live(&t->system->requests, i) && r->kind == REQUEST_EXTERNAL_INVOKE && r->actor == served[0])
            service = r;
    }
    CHECK(service != NULL);
    service->slot++;
    CHECK_EQUAL(ta_actor_wake(t->system, served[0], (ta_bytes){blob, length}), TA_ERROR_INVALID);
    service->slot--;
    CHECK_EQUAL(ta_system_invocation_lookup(t->system, service->invocation) != TA_NIL, 1);
    CHECK_EQUAL(ta_actor_wake(t->system, served[0], (ta_bytes){blob, length}), TA_OK);
    /* the counts move with the region */
    ta_system_config big = config;
    big.max_actors = 2 * config.max_actors;
    size_t need;
    CHECK_EQUAL(ta_system_layout(&t->image, &big, &need), TA_OK);
    void *memory = malloc(need);
    ta_system *moved = t->system;
    CHECK_EQUAL(ta_system_relocate(&moved, (ta_memory){memory, need}, &big), TA_OK);
    free(t->memory);
    t->memory = memory;
    t->system = moved;
    CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, fetcher)), 1u);
    /* the fetch is answered (refused): the request ends, the count with it */
    CHECK_EQUAL(ta_system_resume(t->system, &(ta_resume){0, request, TA_ERROR_INVALID, 0, 0}),
                TA_OK);
    run_all(t);
    CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, fetcher)), 0u);
    length = hibernate(t, fetcher, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(ta_actor_wake(t->system, fetcher, (ta_bytes){blob, length}), TA_OK);
    /* a service ends with its state: its request ends too */
    CHECK_EQUAL(tsys_send(t, served[0], "stop", NULL), TA_OK);
    run_all(t);
    CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, served[0])),
                0u);
    CHECK_EQUAL(t->system->requests.used, SERVICES - 1);
    /* an actor that ends with a live request: a new actor in its slot counts from 0 */
    CHECK_EQUAL(ta_system_terminate(t->system, served[1]), TA_OK);
    run_all(t);
    CHECK_EQUAL(ta_system_spawn(t->system, &spawn, &served[1]), TA_OK);
    run_all(t);
    CHECK_EQUAL(ta_system_actor_requests(t->system, ta_system_resolve_actor(t->system, served[1])),
                0u);
    ecmascript_close(&x);
}

/* ---- the wake queue ---- */

/* The wake queue's actors, checked both ways (each one's wake_prev is the
 * one before it, the tail the last): how many. */
static uint32_t wake_queue_length(const ta_system *system) {
    const ta_actor_links *links = ta_system_actor_links(system);
    uint32_t n = 0, prev = TA_NIL;
    for (uint32_t i = system->wake_queue.head; i != TA_NIL; i = ta_actor_at(system, i)->next) {
        CHECK_EQUAL(links[i].wake_prev, prev);
        CHECK(ta_actor_at(system, i)->flags & ACTOR_FLAG_IN_WAKE_QUEUE);
        prev = i;
        n++;
    }
    CHECK_EQUAL(system->wake_queue.tail, prev);
    return n;
}

#define QUEUED 40u

/* Hibernated actors with an event waiting queue for a TA_EFFECT_WAKE while
 * the outbox is full; one woken before its effect leaves the queue in O(1)
 * (the queue is linked both ways), from anywhere in it, and the others keep
 * their order. */
static void test_wake_queue_unlinks(void) {
    test_system t;
    ta_system_config config = test_system_config();
    config.outbox = 4;
    CHECK(tsys_init(&t,
                    NULLSC("initial='a'><state id='a'><transition event='ping'>"
                           "<log expr=\"'pong'\"/></transition></state>"),
                    NULL, &config));
    static uint32_t actor[QUEUED];
    static unsigned char blobs[QUEUED][4096];
    static size_t lengths[QUEUED];
    for (uint32_t i = 0; i < QUEUED; i++) {
        ta_spawn spawn;
        memset(&spawn, 0, sizeof spawn);
        CHECK_EQUAL(ta_system_spawn(t.system, &spawn, &actor[i]), TA_OK);
        run_all(&t);
    }
    for (uint32_t i = 0; i < QUEUED; i++) {
        ta_status status;
        lengths[i] = hibernate(&t, actor[i], &status);
        CHECK_EQUAL(status, TA_OK);
        CHECK(lengths[i] <= sizeof blobs[i]);
        memcpy(blobs[i], blob, lengths[i]);
    }
    /* four wakes fit the outbox; the other 36 wait in the queue */
    for (uint32_t i = 0; i < QUEUED; i++)
        CHECK_EQUAL(tsys_send(&t, actor[i], "ping", NULL), TA_OK);
    CHECK_EQUAL(wake_queue_length(t.system), QUEUED - 4);
    /* woken from the queue's middle, head and tail, scattered */
    static const uint32_t order[] = {20, 4, 39, 5, 38, 11, 27};
    uint32_t woken = 0;
    for (uint32_t k = 0; k < sizeof order / sizeof order[0]; k++) {
        uint32_t i = order[k];
        CHECK_EQUAL(ta_actor_wake(t.system, actor[i], (ta_bytes){blobs[i], lengths[i]}), TA_OK);
        uint32_t index = ta_system_resolve_actor(t.system, actor[i]);
        CHECK(!(ta_actor_at(t.system, index)->flags & ACTOR_FLAG_IN_WAKE_QUEUE));
        CHECK_EQUAL(ta_system_actor_requests(t.system, index), 0u); /* the word is a count again */
        CHECK_EQUAL(wake_queue_length(t.system), QUEUED - 4 - ++woken);
    }
    /* the first four's effects, then the rest's in the order they queued */
    wakes_seen = 0;
    run_all(&t);
    CHECK_EQUAL(wake_queue_length(t.system), 0u);
    uint32_t expected = 0;
    for (uint32_t i = 0; i < QUEUED; i++) {
        int skipped = 0;
        for (uint32_t k = 0; k < sizeof order / sizeof order[0]; k++)
            skipped |= order[k] == i;
        if (skipped) continue;
        CHECK(expected < (uint32_t)wakes_seen);
        if (expected < (uint32_t)wakes_seen) CHECK_EQUAL(wakes[expected], actor[i]);
        expected++;
    }
    CHECK_EQUAL((uint32_t)wakes_seen, expected);
    tsys_free(&t);
}

/* Session ids wrap around their range, skipping the sessions the system
 * holds, a hibernated one included; a system a session of its range was
 * exported from does not start again. A range of three ids: 1, 2, 3. */
static uint64_t serial_of(test_system *t, uint32_t actor) {
    ta_actor_info info;
    info.size = sizeof info;
    CHECK_EQUAL(ta_actor_info_get(t->system, actor, &info), TA_OK);
    return info.serial;
}
static uint32_t spawn_one(test_system *t, ta_status *status) {
    uint32_t actor = 0;
    ta_spawn spawn = {0, 0, {0, 0}, 0, {0, 0}};
    *status = ta_system_spawn(t->system, &spawn, &actor);
    return actor;
}
static void test_session_ids_wrap_around_their_range(void) {
    test_system t;
    ta_system_config config = test_system_config();
    config.last_serial = 3;
    CHECK(tsys_init(&t, NULLSC("initial='a'><state id='a'/>"), NULL, &config));
    ta_status status;
    uint32_t first = spawn_one(&t, &status), second = spawn_one(&t, &status), third = spawn_one(&t, &status);
    CHECK_EQUAL(serial_of(&t, first), 1u);
    CHECK_EQUAL(serial_of(&t, third), 3u);
    run_all(&t);
    CHECK_EQUAL(ta_system_terminate(t.system, second), TA_OK);
    run_all(&t);
    hibernate(&t, first, &status); /* hibernated: its id is still held */
    CHECK_EQUAL(status, TA_OK);
    uint32_t fourth = spawn_one(&t, &status);
    CHECK_EQUAL(status, TA_OK);
    CHECK_EQUAL(serial_of(&t, fourth), 2u); /* past 3: 1 is held, 2 is free */
    spawn_one(&t, &status);
    CHECK_EQUAL(status, TA_ERROR_LIMIT); /* 1, 2 and 3 are all held */
    CHECK_EQUAL(stats(t.system).spawned, 4u);
    /* an export: the exported session keeps id 3 elsewhere, so the system
     * hands out no id it gave before, though 3 is free here */
    run_all(&t);
    ta_buffer out = {blob, sizeof blob, 0};
    CHECK_EQUAL(ta_actor_export(t.system, third, &out), TA_OK);
    spawn_one(&t, &status);
    CHECK_EQUAL(status, TA_ERROR_LIMIT);
    tsys_free(&t);
    config.last_serial = config.first_serial = 5; /* an empty range */
    memset(&t, 0, sizeof t);
    CHECK(!tsys_init(&t, NULLSC("initial='a'><state id='a'/>"), NULL, &config));
    t.system = NULL;
    tsys_free(&t);
}

/* What a blob holds, read without a system (ta_blob_read and the readers
 * after it), and what the inspection readers of a resident actor give: its
 * name and its queued events (the tinyactors command reads both). */
static void test_blobs_read_without_a_system(void) {
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='open'><state id='open'><transition event='pay' target='paying'/>"
                           "</state><state id='paying'><onentry><send id='reminder' "
                           "event='payment.reminder' delay='10s'/></onentry>"
                           "<transition event='paid' target='settled'/></state>"
                           "<final id='settled'/>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    ta_string_view name = ta_system_actor_name(t.system, a);
    CHECK(name.length == 10 && memcmp(name.pointer, "main.scxml", 10) == 0);
    /* queued events, in the order the actor takes them */
    CHECK_EQUAL(tsys_send(&t, a, "pay", NULL), TA_OK);
    CHECK_EQUAL(tsys_send(&t, a, "item.added", NULL), TA_OK);
    ta_actor_queued queued[1];
    CHECK_EQUAL(ta_system_actor_mailbox(t.system, a, (ta_actor_queued_array){queued, 1}), 2);
    CHECK(queued[0].event.length == 3 && memcmp(queued[0].event.pointer, "pay", 3) == 0);
    CHECK(queued[0].sendid.pointer == NULL);
    run_all(&t);
    CHECK_EQUAL(ta_system_actor_mailbox(t.system, a, (ta_actor_queued_array){queued, 1}), 0);
    CHECK(strcmp(tsys_config(&t, a), "paying") == 0);

    /* a hibernation: its session, chart, image and configuration */
    ta_status status;
    size_t length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    ta_bytes bytes = {blob, length};
    ta_blob_contents contents;
    CHECK_EQUAL(ta_blob_read(bytes, &contents), TA_OK);
    CHECK_EQUAL(contents.kind, TA_BLOB_HIBERNATION);
    CHECK_EQUAL(contents.session_count, 1);
    CHECK_EQUAL(contents.identity, t.system->config.identity);
    CHECK_EQUAL(contents.image_hash, ta_image_view_of(&t.image)->hash);
    ta_actor_info info;
    info.size = sizeof info;
    CHECK_EQUAL(ta_actor_info_get(t.system, a, &info), TA_OK);
    CHECK_EQUAL(contents.session, info.serial);
    ta_blob_session session;
    CHECK_EQUAL(ta_blob_session_at(bytes, 0, &session), TA_OK);
    CHECK_EQUAL(session.session, info.serial);
    CHECK_EQUAL(session.chart, 0);
    CHECK_EQUAL(session.slot, TA_NIL);
    CHECK_EQUAL(session.delayed_count, 0); /* a hibernated actor's stay in the region */
    CHECK(session.macrostep >= 2);
    CHECK_EQUAL(ta_blob_session_at(bytes, 1, &session), TA_ERROR_INVALID);
    CHECK_EQUAL(ta_blob_session_at(bytes, 0, &session), TA_OK);
    uint32_t states[4];
    CHECK_EQUAL(ta_blob_configuration(&session, &t.image, (ta_uint32_array){states, 4}), 1);
    const ta_image_view *view = ta_image_view_of(&t.image);
    ta_string_view id =
        ta_image_view_string(view, ta_chart_states(view, &view->charts[0])[states[0]].id);
    CHECK(id.length == 6 && memcmp(id.pointer, "paying", 6) == 0);
    /* another version, another kind of bytes, damage */
    unsigned char other[1 << 10];
    CHECK(length <= sizeof other);
    memcpy(other, blob, length);
    other[4] ^= 0x40; /* the version */
    CHECK_EQUAL(ta_blob_read((ta_bytes){other, length}, &contents), TA_ERROR_UNSUPPORTED);
    CHECK_EQUAL(contents.kind, TA_BLOB_HIBERNATION);
    CHECK_EQUAL(ta_blob_read((ta_bytes){blob, length - 1}, &contents), TA_ERROR_INVALID);
    CHECK_EQUAL(ta_blob_read((ta_bytes){"TAI1....", 8}, &contents), TA_ERROR_INVALID);
    CHECK_EQUAL(contents.kind, TA_BLOB_UNKNOWN);

    /* an export: its sessions and their delayed sends, in firing order */
    CHECK_EQUAL(ta_actor_wake(t.system, a, bytes), TA_OK);
    run_all(&t);
    ta_buffer out = {blob, sizeof blob, 0};
    CHECK_EQUAL(ta_actor_export(t.system, a, &out), TA_OK);
    bytes = (ta_bytes){blob, out.length};
    CHECK_EQUAL(ta_blob_read(bytes, &contents), TA_OK);
    CHECK_EQUAL(contents.kind, TA_BLOB_EXPORT);
    CHECK_EQUAL(contents.session, info.serial);
    CHECK_EQUAL(contents.migrated, 0);
    CHECK_EQUAL(ta_blob_session_at(bytes, 0, &session), TA_OK);
    CHECK_EQUAL(session.parent, 0);
    CHECK(session.name.length == 10 && memcmp(session.name.pointer, "main.scxml", 10) == 0);
    CHECK_EQUAL(session.delayed_count, 1);
    CHECK_EQUAL(ta_blob_configuration(&session, &t.image, (ta_uint32_array){states, 4}), 1);
    ta_blob_delayed delayed;
    CHECK_EQUAL(ta_blob_delayed_at(&session, 0, &delayed), TA_OK);
    CHECK(delayed.event.length == 16 && memcmp(delayed.event.pointer, "payment.reminder", 16) == 0);
    CHECK(delayed.sendid.length == 8 && memcmp(delayed.sendid.pointer, "reminder", 8) == 0);
    CHECK(delayed.target.pointer == NULL);
    CHECK_EQUAL(delayed.payload_kind, 0);
    CHECK_EQUAL(delayed.due, 10 * t.system->config.ticks_per_second);
    CHECK_EQUAL(ta_blob_delayed_at(&session, 1, &delayed), TA_ERROR_INVALID);
    session.chart = 7; /* a chart the image does not have */
    CHECK_EQUAL(ta_blob_configuration(&session, &t.image, (ta_uint32_array){states, 4}), 0);
    tsys_free(&t);
}

/* ---- damaged hibernation and export blobs are refused, not trusted ---- */

typedef struct damaged_hibernation_header {
    uint32_t magic, version;
    uint32_t chart, instance_bytes;
    uint32_t ids_bytes, identity;
    uint64_t image_hash, serial;
    uint64_t datamodel_bytes;
} damaged_hibernation_header;

typedef struct damaged_export_header {
    uint32_t magic, version;
    uint32_t session_count, flags;
    uint64_t image_hash, serial;
} damaged_export_header;

typedef struct damaged_session_header {
    uint64_t serial, parent;
    uint64_t datamodel_bytes;
    uint32_t chart, slot;
    uint32_t instance_bytes, ids_bytes;
    uint32_t timer_count, timers_bytes;
    uint32_t init_count, name_length;
    uint32_t bytes;
    uint32_t invocation_count, invocations_bytes, pad;
} damaged_session_header;

typedef struct damaged_blob_timer {
    uint64_t due, payload;
    uint32_t route, arg, type, flags;
    uint32_t rank;
    uint32_t payload_kind, payload_length;
    uint32_t target_length, name_length, sendid_length;
    uint32_t trace_flags;
    uint64_t trace_high, trace_low, cause_session, cause_macrostep;
    uint32_t cause_microstep, pad;
} damaged_blob_timer;

enum { DAMAGED_PAYLOAD_BYTES = 1, DAMAGED_PAYLOAD_HANDLE = 2 };

typedef struct blob_corruption {
    size_t offset;
    uint8_t width;
    uint32_t value;
} blob_corruption;

static void apply_corruption(unsigned char *base, const blob_corruption *corruption) {
    if (corruption->width == 1) {
        uint8_t value = (uint8_t)corruption->value;
        memcpy(base + corruption->offset, &value, 1);
    } else if (corruption->width == 2) {
        uint16_t value = (uint16_t)corruption->value;
        memcpy(base + corruption->offset, &value, 2);
    } else {
        uint32_t value = corruption->value;
        memcpy(base + corruption->offset, &value, 4);
    }
}

static void expect_wake_refused(test_system *t, uint32_t actor, ta_bytes blob_bytes) {
    CHECK_EQUAL(ta_actor_wake(t->system, actor, blob_bytes), TA_ERROR_INVALID);
    ta_actor_info info;
    info.size = sizeof info;
    CHECK_EQUAL(ta_actor_info_get(t->system, actor, &info), TA_OK);
    CHECK_EQUAL(info.state, TA_ACTOR_HIBERNATED);
}

static void expect_adopt_refused(ta_system *system, ta_bytes blob_bytes) {
    uint32_t actor = 1;
    CHECK_EQUAL(ta_system_adopt(system, blob_bytes, &actor), TA_ERROR_INVALID);
    CHECK_EQUAL(actor, 0u);
}

static void test_damaged_blobs_refused(void) {
    CHECK_EQUAL(sizeof(damaged_hibernation_header), 48u);
    CHECK_EQUAL(sizeof(damaged_export_header), 32u);
    CHECK_EQUAL(sizeof(damaged_session_header), 72u);
    CHECK_EQUAL(sizeof(damaged_blob_timer), 104u);
    test_system t;
    CHECK(tsys_init(&t,
                    NULLSC("initial='a'><state id='a'><onentry><send event='tick' delay='10s'/>"
                           "</onentry><invoke id='svc' type='svc' src='svc://x'/></state>"),
                    NULL, NULL));
    CHECK_EQUAL(ta_system_boot(t.system), TA_OK);
    uint32_t a = tsys_actor(&t, "main.scxml");
    run_all(&t);
    ta_status status;
    size_t hibernated_length = hibernate(&t, a, &status);
    CHECK_EQUAL(status, TA_OK);
    static unsigned char hibernated[1 << 16], exported[1 << 16], damaged[1 << 16];
    CHECK(hibernated_length <= sizeof hibernated);
    memcpy(hibernated, blob, hibernated_length);
    ta_blob_session hibernation;
    CHECK_EQUAL(ta_blob_session_at((ta_bytes){hibernated, hibernated_length}, 0, &hibernation),
                TA_OK);
    CHECK(hibernation.instance.length >= sizeof(ta_instance));
    size_t instance_at =
        (size_t)((const unsigned char *)hibernation.instance.pointer - hibernated);
    static const blob_corruption header_damage[] = {
        {offsetof(ta_instance, phase), 1, PHASE_EXTERNAL},
        {offsetof(ta_instance, flags), 1, INSTANCE_FLAG_FINAL},
        {offsetof(ta_instance, flags), 1, INSTANCE_FLAG_CANCEL},
        {offsetof(ta_instance, flags), 1, 0x80},
        {offsetof(ta_instance, subphase), 2, 1},
        {offsetof(ta_instance, cursor), 4, 0xFFFFFFFFu},
        {offsetof(ta_instance, cursor2), 4, 1},
    };
    for (size_t i = 0; i < sizeof header_damage / sizeof header_damage[0]; i++) {
        memcpy(damaged, hibernated, hibernated_length);
        apply_corruption(damaged + instance_at, &header_damage[i]);
        expect_wake_refused(&t, a, (ta_bytes){damaged, hibernated_length});
    }
    size_t ids_at = instance_at + hibernation.instance.length;
    static const blob_corruption ids_damage[] = {
        {0, 4, 2}, /* id_count past the chart's invoke slots */
        {0, 4, 0}, /* a record left over */
        {4, 4, 1}, /* slot past the chart's invoke slots */
        {8, 4, TA_SYSTEM_MAX_STRING + 1},
        {8, 4, 1000}, /* length past the record's bytes */
    };
    for (size_t i = 0; i < sizeof ids_damage / sizeof ids_damage[0]; i++) {
        memcpy(damaged, hibernated, hibernated_length);
        apply_corruption(damaged + ids_at, &ids_damage[i]);
        expect_wake_refused(&t, a, (ta_bytes){damaged, hibernated_length});
    }
    CHECK_EQUAL(ta_actor_wake(t.system, a, (ta_bytes){hibernated, hibernated_length}), TA_OK);

    ta_buffer written = {blob, sizeof blob, 0};
    CHECK_EQUAL(ta_actor_export(t.system, a, &written), TA_OK);
    size_t export_length = written.length;
    CHECK(export_length <= sizeof exported);
    memcpy(exported, blob, export_length);
    ta_blob_session session;
    CHECK_EQUAL(ta_blob_session_at((ta_bytes){exported, export_length}, 0, &session), TA_OK);
    CHECK_EQUAL(session.delayed_count, 1);
    size_t export_instance_at =
        (size_t)((const unsigned char *)session.instance.pointer - exported);
    static const blob_corruption export_damage[] = {
        {offsetof(damaged_export_header, flags), 4, 0x2},
    };
    for (size_t i = 0; i < sizeof export_damage / sizeof export_damage[0]; i++) {
        memcpy(damaged, exported, export_length);
        apply_corruption(damaged, &export_damage[i]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    static const blob_corruption session_damage[] = {
        {offsetof(damaged_session_header, slot), 4, 0},
        {offsetof(damaged_session_header, init_count), 4, 1},
        {offsetof(damaged_session_header, timer_count), 4, 2},
        {offsetof(damaged_session_header, invocation_count), 4, 2},
        {offsetof(damaged_session_header, name_length), 4, 0xFFFFFFFFu},
    };
    for (size_t i = 0; i < sizeof session_damage / sizeof session_damage[0]; i++) {
        memcpy(damaged, exported, export_length);
        apply_corruption(damaged + sizeof(damaged_export_header), &session_damage[i]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    for (size_t i = 0; i < sizeof header_damage / sizeof header_damage[0]; i++) {
        memcpy(damaged, exported, export_length);
        apply_corruption(damaged + export_instance_at, &header_damage[i]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    size_t export_ids_at = export_instance_at + session.instance.length;
    for (size_t i = 0; i < sizeof ids_damage / sizeof ids_damage[0]; i++) {
        memcpy(damaged, exported, export_length);
        apply_corruption(damaged + export_ids_at, &ids_damage[i]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    CHECK(session.delayed.length >= sizeof(damaged_blob_timer));
    size_t timers_at = (size_t)((const unsigned char *)session.delayed.pointer - exported);
    static const blob_corruption timer_damage[] = {
        {offsetof(damaged_blob_timer, route), 4, TA_ROUTE_EXTERNAL + 1},
        {offsetof(damaged_blob_timer, arg), 4, 1},
        {offsetof(damaged_blob_timer, type), 4, TA_EVENT_TYPE_EXTERNAL + 1},
        {offsetof(damaged_blob_timer, flags), 4, TA_EVENT_FLAG_FROM_CHILD},
        {offsetof(damaged_blob_timer, flags), 4, 0x20},
        {offsetof(damaged_blob_timer, rank), 4, 1},
        {offsetof(damaged_blob_timer, payload_kind), 4, DAMAGED_PAYLOAD_HANDLE + 1},
        {offsetof(damaged_blob_timer, payload_length), 4, 1},
        {offsetof(damaged_blob_timer, target_length), 4, TA_SYSTEM_MAX_STRING + 1},
        {offsetof(damaged_blob_timer, name_length), 4, TA_NIL},
        {offsetof(damaged_blob_timer, sendid_length), 4, TA_SYSTEM_MAX_STRING + 1},
        {offsetof(damaged_blob_timer, trace_flags), 4, 0x800u},
    };
    for (size_t i = 0; i < sizeof timer_damage / sizeof timer_damage[0]; i++) {
        memcpy(damaged, exported, export_length);
        apply_corruption(damaged + timers_at, &timer_damage[i]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    /* route-specific arguments and a payload length whose 4-aligned size wraps */
    static const blob_corruption timer_pairs[][2] = {
        {{offsetof(damaged_blob_timer, route), 4, TA_ROUTE_CHILD},
         {offsetof(damaged_blob_timer, arg), 4, 2}},
        {{offsetof(damaged_blob_timer, route), 4, TA_ROUTE_EXTERNAL},
         {offsetof(damaged_blob_timer, arg), 4, 1}},
        {{offsetof(damaged_blob_timer, payload_kind), 4, DAMAGED_PAYLOAD_BYTES},
         {offsetof(damaged_blob_timer, payload_length), 4, 0xFFFFFFFEu}},
        {{offsetof(damaged_blob_timer, payload_kind), 4, DAMAGED_PAYLOAD_BYTES},
         {offsetof(damaged_blob_timer, payload_length), 4, 0xFFFFFFFFu}},
    };
    for (size_t i = 0; i < sizeof timer_pairs / sizeof timer_pairs[0]; i++) {
        memcpy(damaged, exported, export_length);
        for (int field = 0; field < 2; field++)
            apply_corruption(damaged + timers_at, &timer_pairs[i][field]);
        expect_adopt_refused(t.system, (ta_bytes){damaged, export_length});
    }
    CHECK_EQUAL(stats(t.system).actors, 0u);
    uint32_t adopted = 0;
    CHECK_EQUAL(ta_system_adopt(t.system, (ta_bytes){exported, export_length}, &adopted), TA_OK);
    CHECK(adopted != 0);
    run_all(&t);
    tsys_free(&t);
}

int main(void) {
    RUN(test_session_ids_wrap_around_their_range);
    RUN(test_damaged_blobs_refused);
    RUN(test_blobs_read_without_a_system);
    RUN(test_roundtrip_and_single_wake);
    RUN(test_watch_ends_with_hibernation);
    RUN(test_timer_wakes_actor);
    RUN(test_children_cancel_terminate);
    RUN(test_error_communication_order);
    RUN(test_cold_sweep);
    RUN(test_names_index);
    RUN(test_stable_point_counts_own_requests);
    RUN(test_wake_queue_unlinks);
    RUN(test_ecmascript_state_survives);
    RUN(test_origin_outlives_its_sender);
    RUN(test_ecmascript_unsupported);
    TEST_MAIN_END();
}
