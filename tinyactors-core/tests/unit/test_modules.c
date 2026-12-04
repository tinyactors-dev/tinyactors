/* Modules of an "ecmascript" chart on QuickJS: a chart-level <script
 * src="*.mjs"> names a module of the image's table; the datamodel compiles
 * it when the chart is attached, its imports from the same image, each
 * once per host; its namespace sits on the chart's object, read-only, and
 * its functions run with the calling session's globals. An import the
 * image lacks, or a module that does not compile, refuses the image with
 * a text naming the file. */
#include "../harness/harness.h"
#include "../support/compile_util.h"
#include <tinyactors/datamodel_ecmascript.h>
#include <tinyactors/host.h>
#include "../support/counting_allocator.h"
#include "../support/host_config.h"

static counting_allocator allocator;

/* pricing imports tax and util/round; round imports tax again. Each
 * module's top level counts its evaluations on the shared realm's global. */
static const test_file FILES[] = {
    {"lib/pricing.mjs",
     "import { rate } from './tax.mjs';\n"
     "import { round2 } from './util/round.mjs';\n"
     "globalThis.pricingLoads = (globalThis.pricingLoads || 0) + 1;\n"
     "let calls = 0;\n"
     "export function total(order) { calls++; return round2(order.net * (1 + rate)); }\n"
     "export function callsSoFar() { return calls; }\n"
     "export function bump() { tries = tries + 1; return tries; }\n"
     "export function leak() { fresh = 1; }\n"},
    {"lib/tax.mjs",
     "globalThis.taxLoads = (globalThis.taxLoads || 0) + 1;\n"
     "export const rate = 0.25;\n"},
    {"lib/util/round.mjs",
     "import { rate } from '../tax.mjs';\n"
     "export const round2 = (x) => Math.round(x * 100) / 100;\n"},
    {NULL, NULL}};

static const char ORDER[] =
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='order' datamodel='ecmascript' "
    "initial='s'>"
    "<script src='lib/pricing.mjs'/><script src='lib/util/round.mjs'/><script src='lib/tax.mjs'/>"
    "<datamodel><data id='tries' expr='0'/></datamodel>"
    "<state id='s'>"
    "<transition event='bump'><log label='bump' expr='pricing.bump()'/></transition>"
    "<transition event='total'>"
    "<log label='total' expr=\"pricing.total({net: 10}) + '/' + pricing.callsSoFar()\"/>"
    "</transition>"
    "<transition event='leak'><script>pricing.leak()</script></transition>"
    "<transition event='overwrite'><assign location='pricing.total' expr='null'/></transition>"
    "<transition event='rename'><assign location='pricing' expr='null'/></transition>"
    "<transition event='loads'>"
    "<log label='loads' expr=\"pricingLoads + ',' + taxLoads + ',' + typeof fresh + ',' + "
    "typeof pricing.total + ',' + round.round2(1.234) + ',' + tax.rate\"/>"
    "</transition>"
    "<transition event='error.execution'><log label='error' expr=\"'execution'\"/></transition>"
    "</state></scxml>";

/* a second chart of the same image, naming the same file */
static const char INVOICE[] =
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='invoice' datamodel='ecmascript' "
    "initial='s'><script src='lib/tax.mjs'/>"
    "<state id='s'><transition event='loads'>"
    "<log label='loads' expr=\"taxLoads + ',' + tax.rate\"/></transition></state></scxml>";

typedef struct world {
    ta_datamodel_ecmascript *ecmascript;
    ta_datamodel_binding binding;
    ta_host *host;
    char log[2048];
} world;

static void world_open(world *w, uint32_t realm) {
    memset(w, 0, sizeof *w);
    ta_datamodel_ecmascript_config ecmascript;
    memset(&ecmascript, 0, sizeof ecmascript);
    ecmascript.size = sizeof ecmascript;
    ecmascript.realm = realm;
    w->ecmascript = ta_datamodel_ecmascript_new(&ecmascript);
    w->binding = ta_datamodel_ecmascript_binding(w->ecmascript);
    test_host_config config;
    memset(&config, 0, sizeof config);
    config.size = sizeof config;
    config.system_id = (ta_string_view){"h", 1};
    config.system.size = sizeof config.system;
    config.system.ticks_per_second = 1000;
    config.datamodels = &w->binding;
    config.datamodel_count = 1;
    config.allocator = allocator.api;
    CHECK_EQUAL(test_host_new(&config, &w->host), TA_OK);
}

static void world_close(world *w) {
    ta_host_free(w->host);
    ta_datamodel_ecmascript_free(w->ecmascript);
}

/* The charts' image, an 8-aligned copy the caller frees. */
typedef struct charts {
    const char *const *texts; /* NULL-ended */
    const test_file *files;
} charts;

static void *compile_charts(const charts *input, size_t *length) {
    ta_compile_options options;
    memset(&options, 0, sizeof options);
    options.size = sizeof options;
    options.resolve = test_resolve;
    options.resolve_context = (void *)input->files;
    static const char *const names[] = {"a.scxml", "b.scxml", "c.scxml"};
    ta_source sources[3];
    uint32_t count = 0;
    for (; input->texts[count]; count++)
        sources[count] = (ta_source){{names[count], 7},
                                     {input->texts[count], (uint32_t)strlen(input->texts[count])}};
    ta_compile_result *result = NULL;
    void *copy = NULL;
    if (ta_compile_charts(&options, (ta_source_list){sources, count}, &result) == TA_OK) {
        ta_string_view image = ta_compile_image(result);
        copy = aligned_alloc(8, (image.length + 7) & ~(size_t)7);
        memcpy(copy, image.pointer, image.length);
        *length = image.length;
    } else {
        print_diagnostics(result);
    }
    ta_compile_free(result);
    return copy;
}

/* Adds the image; the refusal's text into `error` (NULL: none). */
static ta_status add(world *w, const charts *input, ta_buffer *error) {
    size_t length = 0;
    void *image = compile_charts(input, &length);
    CHECK(image != NULL);
    if (!image) return TA_ERROR_INVALID;
    uint32_t segment = 0;
    ta_status status =
        ta_host_add_image(w->host, &(ta_host_image_input){(ta_bytes){image, length}, error}, &segment);
    free(image);
    return status;
}

static uint64_t spawn(world *w, const char *chart) {
    ta_host_chart_ref ref;
    CHECK_EQUAL(ta_host_chart(w->host, ta_string(chart), &ref), TA_OK);
    uint64_t session = 0;
    ta_spawn spawn = {ref.segment, ref.chart, {0, 0}, 0, {0, 0}};
    CHECK_EQUAL(ta_host_spawn(w->host, &spawn, &session), TA_OK);
    return session;
}

static void run(world *w) {
    for (int i = 0; i < 16; i++) {
        ta_run result = ta_host_run(w->host, 100000);
        const ta_host_effect *effects;
        uint32_t n = ta_host_effects(w->host, &effects);
        for (uint32_t k = 0; k < n; k++)
            if (effects[k].kind == TA_EFFECT_LOG) {
                size_t used = strlen(w->log);
                snprintf(w->log + used, sizeof w->log - used, "%.*s:%.*s;",
                         (int)effects[k].auxiliary.length, effects[k].auxiliary.pointer,
                         (int)effects[k].event.length, effects[k].event.pointer);
            }
        ta_host_effects_ack(w->host);
        if (result.status == TA_RUN_IDLE && !n) return;
    }
}

static void send(world *w, uint64_t session, const char *event) {
    ta_event_in in;
    memset(&in, 0, sizeof in);
    in.size = sizeof in;
    in.session = session;
    in.name = ta_string(event);
    CHECK_EQUAL(ta_host_send(w->host, &in), TA_OK);
    run(w);
}

static void check_log(world *w, const char *wanted) {
    CHECK(strcmp(w->log, wanted) == 0);
    if (strcmp(w->log, wanted) != 0) fprintf(stderr, "  got \"%s\"\n  want \"%s\"\n", w->log, wanted);
    w->log[0] = 0;
}

/* Each module is evaluated once, whatever imports it and however many
 * charts of the image declare it; sessions read and write their own <data>
 * through one module function, whose module-level counter counts both. */
static void sessions_share_modules(uint32_t realm) {
    world w;
    world_open(&w, realm);
    static const char *const texts[] = {ORDER, INVOICE, NULL};
    CHECK_EQUAL(add(&w, &(charts){texts, FILES}, NULL), TA_OK);
    uint64_t first = spawn(&w, "order"), second = spawn(&w, "order"), invoice = spawn(&w, "invoice");
    run(&w);
    send(&w, first, "loads");
    send(&w, invoice, "loads");
    check_log(&w, "loads:1,1,undefined,function,1.23,0.25;loads:1,0.25;");
    send(&w, first, "bump");
    send(&w, first, "bump");
    send(&w, second, "bump");
    check_log(&w, "bump:1;bump:2;bump:1;");
    send(&w, first, "total");
    send(&w, second, "total");
    if (realm == TA_DATAMODEL_ECMASCRIPT_REALM_SHARED)
        check_log(&w, "total:12.5/1;total:12.5/2;"); /* one module per host */
    else
        check_log(&w, "total:12.5/1;total:12.5/1;"); /* one per session's context */
    /* module code is strict: a write to a name no session declares throws */
    send(&w, first, "leak");
    check_log(&w, "error:execution;");
    /* the namespace and its bindings are read-only to the chart */
    send(&w, first, "overwrite");
    send(&w, first, "rename");
    check_log(&w, "error:execution;error:execution;");
    send(&w, first, "loads");
    check_log(&w, "loads:1,1,undefined,function,1.23,0.25;");
    world_close(&w);
}

static void test_sessions_share_modules(void) {
    sessions_share_modules(TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
}

static void test_isolated_sessions_load_their_own(void) {
    sessions_share_modules(TA_DATAMODEL_ECMASCRIPT_REALM_ISOLATED);
}

static void check_refusal(const char *chart, const test_file *files, const char *wanted) {
    world w;
    world_open(&w, TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
    char text[512];
    ta_buffer error = {text, sizeof text, 0};
    const char *const texts[] = {chart, NULL};
    CHECK_EQUAL(add(&w, &(charts){texts, files}, &error), TA_ERROR_UNSUPPORTED);
    int same = error.length >= strlen(wanted) && memcmp(text, wanted, strlen(wanted)) == 0;
    CHECK(same);
    if (!same) fprintf(stderr, "  got \"%.*s\"\n  want \"%s...\"\n", (int)error.length, text, wanted);
    /* the host goes on: the same file, made whole, is added */
    const char *const fine[] = {ORDER, NULL};
    CHECK_EQUAL(add(&w, &(charts){fine, FILES}, NULL), TA_OK);
    spawn(&w, "order");
    run(&w);
    world_close(&w);
}

/* An import the image lacks and a module that does not compile each refuse
 * the image, naming the files; a module that throws as it runs too. */
static void test_refusals(void) {
    static const char BROKEN[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='broken' datamodel='ecmascript'>"
        "<script src='lib/pricing.mjs'/><state id='s'/></scxml>";
    static const test_file missing[] = {
        {"lib/pricing.mjs", "import { rate } from './tax.mjs';\nexport const total = 1;\n"},
        {NULL, NULL}};
    check_refusal(BROKEN, missing,
                  "`./tax.mjs`, imported by `lib/pricing.mjs`, is not in the image: declare it "
                  "with `<script src>`");
    static const test_file syntax[] = {
        {"lib/pricing.mjs", "export const total = 1;\nexport function (\n"}, {NULL, NULL}};
    check_refusal(BROKEN, syntax, "`lib/pricing.mjs` line 2: SyntaxError: ");
    static const test_file throws[] = {
        {"lib/pricing.mjs", "throw new Error('no prices today');\n"}, {NULL, NULL}};
    check_refusal(BROKEN, throws, "`lib/pricing.mjs`: Error: no prices today");
    /* an import of a module the image holds, whose own import it lacks */
    static const char BOTH[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='broken' datamodel='ecmascript'>"
        "<script src='lib/pricing.mjs'/><script src='lib/tax.mjs'/><state id='s'/></scxml>";
    static const test_file deep[] = {
        {"lib/pricing.mjs", "import { rate } from './tax.mjs';\nexport const total = rate;\n"},
        {"lib/tax.mjs", "import { base } from './base/rates.mjs';\nexport const rate = base;\n"},
        {NULL, NULL}};
    check_refusal(BOTH, deep,
                  "`./base/rates.mjs`, imported by `lib/tax.mjs`, is not in the image: declare it "
                  "with `<script src>`");
}

/* A refused image leaves no module half resolved: the same image refused
 * twice gives the same text, and a whole one with the same keys runs. */
static void test_refused_twice(void) {
    world w;
    world_open(&w, TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
    static const char CHART[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='checkout' datamodel='ecmascript'>"
        "<script src='lib/a.mjs'/><script src='lib/b.mjs'/><state id='s'/></scxml>";
    static const test_file files[] = {
        {"lib/a.mjs", "import { b } from './b.mjs';\nexport const a = b;\n"},
        {"lib/b.mjs", "import { c } from './c.mjs';\nexport const b = c;\n"},
        {NULL, NULL}};
    const char *const texts[] = {CHART, NULL};
    for (int i = 0; i < 2; i++) {
        char text[256];
        ta_buffer error = {text, sizeof text, 0};
        CHECK_EQUAL(add(&w, &(charts){texts, files}, &error), TA_ERROR_UNSUPPORTED);
        static const char wanted[] =
            "`./c.mjs`, imported by `lib/b.mjs`, is not in the image: declare it with `<script src>`";
        CHECK(error.length == sizeof wanted - 1 && memcmp(text, wanted, error.length) == 0);
    }
    world_close(&w);
}

/* Two images with different texts of one file, in one host: each runs its own. */
static void test_two_versions(void) {
    world w;
    world_open(&w, TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
    static const char ONE[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='one' datamodel='ecmascript'>"
        "<script src='lib/tax.mjs'/><state id='s'><transition event='rate'>"
        "<log label='one' expr='tax.rate'/></transition></state></scxml>";
    static const char TWO[] =
        "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='two' datamodel='ecmascript'>"
        "<script src='lib/tax.mjs'/><state id='s'><transition event='rate'>"
        "<log label='two' expr='tax.rate'/></transition></state></scxml>";
    static const test_file quarter[] = {{"lib/tax.mjs", "export const rate = 0.25;\n"}, {NULL, NULL}};
    static const test_file half[] = {{"lib/tax.mjs", "export const rate = 0.5;\n"}, {NULL, NULL}};
    const char *const one[] = {ONE, NULL}, *const two[] = {TWO, NULL};
    CHECK_EQUAL(add(&w, &(charts){one, quarter}, NULL), TA_OK);
    CHECK_EQUAL(add(&w, &(charts){two, half}, NULL), TA_OK);
    uint64_t first = spawn(&w, "one"), second = spawn(&w, "two");
    run(&w);
    send(&w, first, "rate");
    send(&w, second, "rate");
    check_log(&w, "one:0.25;two:0.5;");
    world_close(&w);
}

/* ---- module state is the host's, never stored ---------------------------------- */

static const char KEEPER[] =
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='keeper' datamodel='ecmascript' "
    "initial='s'><script src='lib/pricing.mjs'/><script src='lib/util/round.mjs'/>"
    "<script src='lib/tax.mjs'/><datamodel><data id='kept'/></datamodel>"
    "<state id='s'><transition event='keep'><assign location='kept' expr='pricing.total'/>"
    "</transition></state></scxml>";

/* The order's version 2: one more <data>, so another image, whose modules
 * the host loads again under its own hash. */
static const char ORDER_2[] =
    "<scxml xmlns='http://www.w3.org/2005/07/scxml' name='order' datamodel='ecmascript' "
    "initial='s'><script src='lib/pricing.mjs'/><script src='lib/util/round.mjs'/>"
    "<script src='lib/tax.mjs'/>"
    "<datamodel><data id='tries' expr='0'/><data id='version' expr='2'/></datamodel>"
    "<state id='s'>"
    "<transition event='bump'><log label='bump' expr='pricing.bump()'/></transition>"
    "<transition event='total'>"
    "<log label='total' expr=\"pricing.total({net: 10}) + '/' + pricing.callsSoFar()\"/>"
    "</transition></state></scxml>";

/* The image of `input`, kept for a restore. */
typedef struct kept_image {
    void *bytes;
    size_t length;
} kept_image;

static kept_image add_kept(world *w, const charts *input) {
    kept_image image = {NULL, 0};
    image.bytes = compile_charts(input, &image.length);
    CHECK(image.bytes != NULL);
    uint32_t segment = 0;
    CHECK_EQUAL(ta_host_add_image(w->host,
                                  &(ta_host_image_input){(ta_bytes){image.bytes, image.length}, NULL},
                                  &segment),
                TA_OK);
    return image;
}

/* Hibernates the session and wakes it from its blob. */
static void hibernate_and_wake(world *w, uint64_t session) {
    ta_bytes written = {NULL, 0};
    CHECK_EQUAL(ta_host_hibernate(w->host, session, &written), TA_OK);
    void *blob = malloc(written.length ? written.length : 1);
    memcpy(blob, written.pointer, written.length);
    size_t length = written.length;
    ta_host_effects_ack(w->host);
    CHECK_EQUAL(ta_host_wake(w->host, session, (ta_bytes){blob, length}), TA_OK);
    free(blob);
    run(w);
}

/* The host and its datamodel taken out of memory and restored from their
 * snapshots: a new datamodel, which evaluates the modules again. */
static void snapshot_and_restore(world *w, const kept_image *image) {
    ta_buffer written = {NULL, 0, 0};
    CHECK_EQUAL(ta_host_snapshot(w->host, &written), TA_ERROR_NO_MEMORY);
    void *host_bytes = aligned_alloc(8, (written.length + 7) & ~(size_t)7);
    written = (ta_buffer){host_bytes, written.length, 0};
    CHECK_EQUAL(ta_host_snapshot(w->host, &written), TA_OK);
    size_t host_length = written.length;
    written = (ta_buffer){NULL, 0, 0};
    CHECK_EQUAL(ta_datamodel_ecmascript_snapshot(w->ecmascript, &written), TA_ERROR_NO_MEMORY);
    void *datamodel_bytes = malloc(written.length ? written.length : 1);
    written = (ta_buffer){datamodel_bytes, written.length, 0};
    CHECK_EQUAL(ta_datamodel_ecmascript_snapshot(w->ecmascript, &written), TA_OK);
    size_t datamodel_length = written.length;
    world_close(w);
    w->ecmascript = ta_datamodel_ecmascript_new(NULL);
    w->binding = ta_datamodel_ecmascript_binding(w->ecmascript);
    test_host_config config;
    memset(&config, 0, sizeof config);
    config.size = sizeof config;
    config.system_id = (ta_string_view){"h", 1};
    config.system.size = sizeof config.system;
    config.system.ticks_per_second = 1000;
    config.datamodels = &w->binding;
    config.datamodel_count = 1;
    config.allocator = allocator.api;
    ta_bytes images[1] = {{image->bytes, image->length}};
    CHECK_EQUAL(test_host_restore(&config,
                                  &(ta_host_snapshot_input){{0, 0}, {host_bytes, host_length}, images, 1, 0},
                                  &w->host),
                TA_OK);
    CHECK_EQUAL(ta_datamodel_ecmascript_restore(w->ecmascript, (ta_bytes){datamodel_bytes, datamodel_length}),
                TA_OK);
    free(host_bytes);
    free(datamodel_bytes);
    run(w);
}

/* A session's <data> survives hibernation, a migration and a snapshot; the
 * module's counter is the host's: hibernation keeps it, a new version's
 * modules count from their start, and a restore evaluates them again. */
static void test_module_state_is_not_stored(void) {
    world w;
    world_open(&w, TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
    static const char *const texts[] = {ORDER, NULL};
    kept_image image = add_kept(&w, &(charts){texts, FILES});
    uint64_t order = spawn(&w, "order");
    run(&w);
    send(&w, order, "bump");
    send(&w, order, "total");
    check_log(&w, "bump:1;total:12.5/1;");
    hibernate_and_wake(&w, order);
    send(&w, order, "bump");
    send(&w, order, "total");
    check_log(&w, "bump:2;total:12.5/2;");
    snapshot_and_restore(&w, &image);
    send(&w, order, "bump");
    send(&w, order, "total");
    check_log(&w, "bump:3;total:12.5/1;");
    static const char *const second[] = {ORDER_2, NULL};
    kept_image version_2 = add_kept(&w, &(charts){second, FILES});
    uint32_t migration = 0;
    CHECK_EQUAL(ta_host_migrate(w.host, &(ta_host_migration){ta_string("order"), 0, 0, 0, 0}, &migration),
                TA_OK);
    run(&w);
    send(&w, order, "bump");
    send(&w, order, "total");
    check_log(&w, "bump:4;total:12.5/1;");
    world_close(&w);
    free(image.bytes);
    free(version_2.bytes);
}

/* A session that holds a module's function in a variable cannot be written
 * out: hibernate refuses it, naming the variable, and it stays resident. */
static void test_a_module_function_stays_resident(void) {
    world w;
    world_open(&w, TA_DATAMODEL_ECMASCRIPT_REALM_SHARED);
    static const char *const texts[] = {KEEPER, NULL};
    CHECK_EQUAL(add(&w, &(charts){texts, FILES}, NULL), TA_OK);
    uint64_t keeper = spawn(&w, "keeper");
    run(&w);
    send(&w, keeper, "keep");
    ta_bytes written = {NULL, 0};
    CHECK_EQUAL(ta_host_hibernate(w.host, keeper, &written), TA_ERROR_UNSUPPORTED);
    const char *why = ta_datamodel_ecmascript_last_error(w.ecmascript);
    CHECK(why != NULL && strstr(why, "kept") != NULL);
    if (why && !strstr(why, "kept")) fprintf(stderr, "  last error: %s\n", why);
    send(&w, keeper, "keep"); /* resident: it still runs */
    world_close(&w);
}

int main(void) {
    counting_init(&allocator);
    RUN(test_sessions_share_modules);
    RUN(test_isolated_sessions_load_their_own);
    RUN(test_refusals);
    RUN(test_refused_twice);
    RUN(test_two_versions);
    RUN(test_module_state_is_not_stored);
    RUN(test_a_module_function_stays_resident);
    CHECK_EQUAL(allocator.live_bytes, 0);
    TEST_MAIN_END();
}
