/* The execution profiles (bench/profiles/README.md) on Tinyscript and QuickJS-ng, through each
 * engine's public C API, with bench/profiles/orders.js as the program:
 *
 *   once       load and execute: compile and prepare the program, open a session, call
 *              main(1), run its promise jobs, then summary()
 *   repeated   the program loaded once, then 50 calls, main(seed) and summary() for seeds 1 to
 *              50, each in turn
 *   sessions   the program loaded once, 100 sessions opened, then the 10,000 events of
 *              EVENTS (bench/profiles/events.mjs) delivered to their sessions in the file's
 *              order with deliver(text), each followed by its promise jobs, then summary() in
 *              every session
 *
 *   profiles PROGRAM EVENTS tinyscript|quickjs once|repeated|sessions
 *
 * Each run of a profile includes its load. Prints the result (the sum of the summaries) on one
 * line and the median wall time of MEASUREMENTS runs of the profile, in milliseconds, on the
 * next. A failure exits 1 with what
 * failed on standard error. */
#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"
#include "quickjs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    COMPILE_BYTES = 16 * 1024 * 1024,
    COMPILE_CACHE_BYTES = 4 * 1024 * 1024,
    IMAGE_BYTES = 2 * 1024 * 1024,
    MODULE_BYTES = 2 * 1024 * 1024,
    EXECUTOR_BYTES = 1024 * 1024,
    SESSION_CEILING = 16 * 1024 * 1024,
    SESSIONS = 100,
    CALLS = 50,
    MEASUREMENTS = 5,
    FUEL = 100000000,
};

typedef enum { PROFILE_ONCE, PROFILE_REPEATED, PROFILE_SESSIONS } profile;

typedef struct {
    uint32_t session;
    const char *text;
    size_t length;
} event;

typedef struct {
    const char *path;
    unsigned char *source;
    size_t length;
    event *events;
    size_t event_count;
} inputs;

static _Noreturn void fail(const char *what)
{
    fprintf(stderr, "profiles: %s\n", what);
    exit(1);
}

static double seconds(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) fail("no monotonic clock");
    return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

static unsigned char *read_file(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) fail("cannot read a file");
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) fail("cannot read a file");
    *length = (size_t)size;
    unsigned char *bytes = malloc(*length + 1);
    if (bytes == NULL || fread(bytes, 1, *length, file) != *length) fail("cannot read a file");
    bytes[*length] = 0;
    fclose(file);
    return bytes;
}

/* EVENTS: one event a line, the session's number, a tab and the JSON text. */
static void read_events(inputs *in, const char *path)
{
    size_t length;
    char *text = (char *)read_file(path, &length);
    size_t lines = 0;
    for (size_t i = 0; i < length; ++i) lines += text[i] == '\n';
    in->events = malloc(lines * sizeof *in->events);
    if (in->events == NULL) fail("out of memory");
    for (char *line = text; line < text + length;) {
        char *end = strchr(line, '\n');
        char *tab = strchr(line, '\t');
        if (end == NULL || tab == NULL || tab > end) fail("EVENTS: a line is not a session, a tab and an event");
        *end = 0;
        in->events[in->event_count++] = (event){(uint32_t)strtoul(line, NULL, 10), tab + 1, (size_t)(end - tab - 1)};
        if (in->events[in->event_count - 1].session >= SESSIONS) fail("EVENTS: a session out of range");
        line = end + 1;
    }
}

/* ---- Tinyscript: an image prepared once, a realm per session on one executor ---- */

typedef struct {
    const ta_tinyscript_module *module;
    ta_tinyscript_executor *executor;
    uint16_t *units; /* an event's text as UTF-16LE */
    size_t unit_capacity;
} tinyscript;

static void *heap_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    void *pointer = NULL;
    return posix_memalign(&pointer, align < sizeof(void *) ? sizeof(void *) : align, size) == 0 ? pointer : NULL;
}

static void heap_release(void *context, void *pointer, size_t size)
{
    (void)context;
    (void)size;
    free(pointer);
}

static void tinyscript_load(tinyscript *engine, const inputs *in)
{
    static void *compile, *image, *module, *executor;
    if (!compile) {
        compile = malloc(COMPILE_BYTES);
        image = malloc(IMAGE_BYTES);
        module = malloc(MODULE_BYTES);
        executor = malloc(EXECUTOR_BYTES);
        if (!compile || !image || !module || !executor) fail("out of memory");
    }
    const ta_tinyscript_source source = {{(const uint8_t *)in->path, strlen(in->path)}, {in->source, in->length}};
    const ta_tinyscript_compile_request request = {.sources = &source, .source_count = 1, .workspace = {compile, COMPILE_BYTES, 0}};
    ta_tinyscript_compile_result compiled = {.image = {image, IMAGE_BYTES, 0}};
    ta_tinyscript_status status = ta_tinyscript_compile(&request, &compiled);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "profiles: tinyscript: the compiler refused the program (status %d) at byte %u: %s\n", (int)status,
                compiled.diagnostic.offset, compiled.diagnostic.message ? compiled.diagnostic.message : "no message");
        exit(1);
    }
    ta_tinyscript_prepare_request prepare = {{image, compiled.image.length}, {module, MODULE_BYTES, 0}};
    ta_tinyscript_prepare_result prepared;
    if (ta_tinyscript_prepare(&prepare, &prepared) != TA_TINYSCRIPT_OK) fail("tinyscript: the image does not prepare");
    engine->module = prepared.module;
    if (ta_tinyscript_open_executor(&(ta_tinyscript_executor_request){
            .workspace = {executor, EXECUTOR_BYTES, 0},
            .allocator = {NULL, heap_allocate, heap_release},
            .compile_cache_bytes = COMPILE_CACHE_BYTES}, &engine->executor) != TA_TINYSCRIPT_OK)
        fail("tinyscript: no executor");
}

static void tinyscript_unload(tinyscript *engine)
{
    if (ta_tinyscript_close_executor(engine->executor) != TA_TINYSCRIPT_OK) fail("tinyscript: the executor does not close");
}

static ta_tinyscript_invocation *tinyscript_open(const tinyscript *engine)
{
    ta_tinyscript_invocation *realm;
    if (ta_tinyscript_open_realm(&(ta_tinyscript_realm_request){.module = engine->module, .executor = engine->executor,
            .workspace = {NULL, SESSION_CEILING, 0}, .slot_count = 1}, &realm) != TA_TINYSCRIPT_OK)
        fail("tinyscript: no session");
    return realm;
}

/* A call of an export with the realm's slot 0 as its argument, or none, run to its end, then
 * the promise jobs it left. Returns its result, a Number. */
static double tinyscript_call(ta_tinyscript_invocation *realm, const char *name, uint32_t arguments)
{
    static const uint32_t slot = 0;
    ta_tinyscript_call_request call = {{(const uint8_t *)name, strlen(name)}, &slot, arguments};
    ta_tinyscript_outcome outcome;
    ta_tinyscript_status status = ta_tinyscript_call(realm, &call);
    if (status != TA_TINYSCRIPT_OK) fail("tinyscript: a call is refused");
    while ((status = ta_tinyscript_run(realm, FUEL, &outcome)) == TA_TINYSCRIPT_YIELD) {}
    if (status != TA_TINYSCRIPT_DONE) fail("tinyscript: a call does not finish");
    ta_tinyscript_buffer storage = {0};
    ta_tinyscript_value value;
    if (ta_tinyscript_read_result(realm, &storage, &value) != TA_TINYSCRIPT_OK || value.kind != TA_TINYSCRIPT_NUMBER_VALUE)
        fail("tinyscript: a call returns no Number");
    double result = value.number;
    while ((status = ta_tinyscript_run_jobs(realm)) == TA_TINYSCRIPT_OK) {
        while ((status = ta_tinyscript_run(realm, FUEL, &outcome)) == TA_TINYSCRIPT_YIELD) {}
        if (status != TA_TINYSCRIPT_DONE) fail("tinyscript: a promise job does not finish");
    }
    if (status != TA_TINYSCRIPT_DONE) fail("tinyscript: the promise jobs do not start");
    return result;
}

static double tinyscript_number(ta_tinyscript_invocation *realm, const char *name, double number)
{
    const ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = number};
    if (ta_tinyscript_write_slot(realm, 0, &value) != TA_TINYSCRIPT_OK) fail("tinyscript: a slot is refused");
    return tinyscript_call(realm, name, 1);
}

static double tinyscript_text(tinyscript *engine, ta_tinyscript_invocation *realm, const event *e)
{
    if (e->length > engine->unit_capacity) {
        free(engine->units);
        engine->unit_capacity = e->length * 2;
        engine->units = malloc(engine->unit_capacity * sizeof *engine->units);
        if (engine->units == NULL) fail("out of memory");
    }
    uint8_t *bytes = (uint8_t *)engine->units;
    for (size_t i = 0; i < e->length; ++i) { bytes[2 * i] = (uint8_t)e->text[i]; bytes[2 * i + 1] = 0; }
    const ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE, .bytes = {bytes, e->length * 2}};
    if (ta_tinyscript_write_slot(realm, 0, &value) != TA_TINYSCRIPT_OK) fail("tinyscript: a slot is refused");
    return tinyscript_call(realm, "deliver", 1);
}

static double tinyscript_profile(const inputs *in, profile which)
{
    tinyscript engine = {0};
    tinyscript_load(&engine, in);
    double sum = 0;
    if (which == PROFILE_ONCE || which == PROFILE_REPEATED) {
        ta_tinyscript_invocation *realm = tinyscript_open(&engine);
        for (int seed = 1; seed <= (which == PROFILE_ONCE ? 1 : CALLS); ++seed) {
            tinyscript_number(realm, "main", seed);
            sum += tinyscript_call(realm, "summary", 0);
        }
        ta_tinyscript_close_realm(realm);
    } else {
        ta_tinyscript_invocation *realms[SESSIONS];
        for (int i = 0; i < SESSIONS; ++i) realms[i] = tinyscript_open(&engine);
        for (size_t i = 0; i < in->event_count; ++i) tinyscript_text(&engine, realms[in->events[i].session], &in->events[i]);
        for (int i = 0; i < SESSIONS; ++i) {
            sum += tinyscript_call(realms[i], "summary", 0);
            ta_tinyscript_close_realm(realms[i]);
        }
    }
    tinyscript_unload(&engine);
    free(engine.units);
    return sum;
}

/* ---- QuickJS-ng: the module compiled once to bytecode, a context per session ---- */

typedef struct {
    JSContext *context;
    JSValue namespace;
} quickjs_session;

static JSValue quickjs_check(JSContext *context, JSValue value, const char *what)
{
    if (JS_IsException(value)) {
        JSValue error = JS_GetException(context);
        const char *message = JS_ToCString(context, error);
        fprintf(stderr, "profiles: quickjs: %s: %s\n", what, message ? message : "?");
        exit(1);
    }
    return value;
}

static quickjs_session quickjs_open(JSRuntime *runtime, const uint8_t *bytecode, size_t length)
{
    JSContext *context = JS_NewContext(runtime);
    if (context == NULL) fail("quickjs: no context");
    JSValue module = quickjs_check(context, JS_ReadObject(context, bytecode, length, JS_READ_OBJ_BYTECODE), "read the module");
    JSValue evaluated = quickjs_check(context, JS_EvalFunction(context, JS_DupValue(context, module)), "evaluate the module");
    JS_FreeValue(context, evaluated);
    JSValue namespace = JS_GetModuleNamespace(context, JS_VALUE_GET_PTR(module));
    JS_FreeValue(context, module);
    return (quickjs_session){context, namespace};
}

static void quickjs_close(quickjs_session *session)
{
    JS_FreeValue(session->context, session->namespace);
    JS_FreeContext(session->context);
}

/* A call of an export with one argument, or none when argument is NULL, then its promise jobs. */
static double quickjs_call(quickjs_session *session, const char *name, JSValue *argument)
{
    int count = argument != NULL;
    JSContext *context = session->context;
    JSValue function = JS_GetPropertyStr(context, session->namespace, name);
    JSValue result = quickjs_check(context, JS_Call(context, function, JS_UNDEFINED, count, argument), name);
    double number;
    if (JS_ToFloat64(context, &number, result) < 0) fail("quickjs: a call returns no Number");
    JS_FreeValue(context, result);
    JS_FreeValue(context, function);
    if (argument != NULL) JS_FreeValue(context, *argument);
    JSContext *ran;
    int status;
    while ((status = JS_ExecutePendingJob(JS_GetRuntime(context), &ran)) > 0) {}
    if (status < 0) fail("quickjs: a promise job threw");
    return number;
}

static double quickjs_profile(const inputs *in, profile which)
{
    JSRuntime *runtime = JS_NewRuntime();
    if (runtime == NULL) fail("quickjs: no runtime");
    /* Load: compile the module once, to bytecode every session reads. */
    JSContext *compiler = JS_NewContext(runtime);
    JSValue compiled = quickjs_check(compiler, JS_Eval(compiler, (const char *)in->source, in->length, in->path,
                                                       JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY), "compile");
    size_t length;
    uint8_t *bytecode = JS_WriteObject(compiler, &length, compiled, JS_WRITE_OBJ_BYTECODE);
    if (bytecode == NULL) fail("quickjs: no bytecode");
    JS_FreeValue(compiler, compiled);
    double sum = 0;
    if (which == PROFILE_ONCE || which == PROFILE_REPEATED) {
        quickjs_session session = quickjs_open(runtime, bytecode, length);
        for (int seed = 1; seed <= (which == PROFILE_ONCE ? 1 : CALLS); ++seed) {
            JSValue argument = JS_NewFloat64(session.context, seed);
            quickjs_call(&session, "main", &argument);
            sum += quickjs_call(&session, "summary", NULL);
        }
        quickjs_close(&session);
    } else {
        quickjs_session *sessions = malloc(SESSIONS * sizeof *sessions);
        if (sessions == NULL) fail("out of memory");
        for (int i = 0; i < SESSIONS; ++i) sessions[i] = quickjs_open(runtime, bytecode, length);
        for (size_t i = 0; i < in->event_count; ++i) {
            quickjs_session *session = &sessions[in->events[i].session];
            JSValue argument = JS_NewStringLen(session->context, in->events[i].text, in->events[i].length);
            quickjs_call(session, "deliver", &argument);
        }
        for (int i = 0; i < SESSIONS; ++i) {
            sum += quickjs_call(&sessions[i], "summary", NULL);
            quickjs_close(&sessions[i]);
        }
        free(sessions);
    }
    js_free(compiler, bytecode);
    JS_FreeContext(compiler);
    JS_FreeRuntime(runtime);
    return sum;
}

static int sort_double(const void *left, const void *right)
{
    double a = *(const double *)left, b = *(const double *)right;
    return (a > b) - (a < b);
}

int main(int count, char **arguments)
{
    if (count != 5) fail("usage: profiles PROGRAM EVENTS tinyscript|quickjs once|repeated|sessions");
    inputs in = {.path = arguments[1]};
    in.source = read_file(arguments[1], &in.length);
    read_events(&in, arguments[2]);
    int quickjs = strcmp(arguments[3], "quickjs") == 0;
    if (!quickjs && strcmp(arguments[3], "tinyscript") != 0) fail("the engine is tinyscript or quickjs");
    profile which = strcmp(arguments[4], "once") == 0 ? PROFILE_ONCE : strcmp(arguments[4], "repeated") == 0 ? PROFILE_REPEATED
                  : strcmp(arguments[4], "sessions") == 0 ? PROFILE_SESSIONS : (fail("the profile is once, repeated or sessions"), PROFILE_ONCE);
    double times[MEASUREMENTS];
    double result = 0;
    for (int i = 0; i < MEASUREMENTS; ++i) {
        double begin = seconds();
        double sum = quickjs ? quickjs_profile(&in, which) : tinyscript_profile(&in, which);
        times[i] = (seconds() - begin) * 1000;
        if (i > 0 && sum != result) fail("the result differs between runs");
        result = sum;
    }
    qsort(times, MEASUREMENTS, sizeof *times, sort_double);
    printf("%.17g\n%.3f\n", result, times[MEASUREMENTS / 2]);
    return 0;
}
