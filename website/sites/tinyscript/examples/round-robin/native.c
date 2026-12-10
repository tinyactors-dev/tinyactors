#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"
#include "quickjs.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    COMPILE_WORKSPACE_BYTES = 8u << 20,
    IMAGE_CAPACITY_BYTES = 256u << 10,
    ENGINE_WORKSPACE_BYTES = 256u << 10,
    HOST_PACKET_BYTES = 4096,
    HOST_SCRATCH_BYTES = 16384,
    SESSION_HEAP_CAP_BYTES = 4u << 20,
    FUEL_SLICE = 50000000
};

typedef struct {
    size_t live_bytes;
    size_t peak_bytes;
} allocator_meter;

typedef struct {
    const char *name;
    uint32_t sessions;
    uint32_t warmup_sweeps;
    uint32_t measure_sweeps;
} rr_scenario;

typedef struct {
    const char *source;
    size_t source_length;
} source_view;

typedef struct {
    const char *name;
    const JSValue *arguments;
    int argument_count;
} quickjs_call;

typedef struct {
    JSRuntime *runtime;
    JSContext *context;
    JSValue tick_fn;
} quickjs_instance;

static uint8_t compile_workspace[COMPILE_WORKSPACE_BYTES];
static uint8_t image_storage[IMAGE_CAPACITY_BYTES];
static uint8_t engine_workspace[ENGINE_WORKSPACE_BYTES];
static uint8_t host_packet[HOST_PACKET_BYTES];
static uint8_t host_scratch[HOST_SCRATCH_BYTES];

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * UINT64_C(1000000000) + (uint64_t)ts.tv_nsec;
}

static uint64_t read_rss_bytes(void)
{
    FILE *file = fopen("/proc/self/status", "r");
    if (!file) return 0;
    char line[256];
    uint64_t rss_kib = 0;
    while (fgets(line, sizeof line, file)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            rss_kib = strtoull(line + 6, NULL, 10);
            break;
        }
    }
    fclose(file);
    return rss_kib * UINT64_C(1024);
}

static void *tracked_allocate(void *context, size_t size, size_t alignment)
{
    allocator_meter *meter = (allocator_meter *)context;
    void *pointer = NULL;
    size_t actual = alignment < sizeof(void *) ? sizeof(void *) : alignment;
    if (posix_memalign(&pointer, actual, size) != 0) return NULL;
    meter->live_bytes += size;
    if (meter->live_bytes > meter->peak_bytes) meter->peak_bytes = meter->live_bytes;
    return pointer;
}

static void tracked_release(void *context, void *pointer, size_t size)
{
    allocator_meter *meter = (allocator_meter *)context;
    if (!pointer) return;
    meter->live_bytes -= size;
    free(pointer);
}

static size_t qjs_usable_size(const void *pointer)
{
    if (!pointer) return 0;
    const size_t *header = (const size_t *)pointer - 2;
    return header[0];
}

static void *qjs_calloc(void *opaque, size_t count, size_t size)
{
    allocator_meter *meter = (allocator_meter *)opaque;
    size_t total = count * size;
    size_t *raw = (size_t *)calloc(1, total + 2 * sizeof(size_t));
    if (!raw) return NULL;
    raw[0] = total;
    meter->live_bytes += total;
    if (meter->live_bytes > meter->peak_bytes) meter->peak_bytes = meter->live_bytes;
    return raw + 2;
}

static void *qjs_malloc(void *opaque, size_t size)
{
    allocator_meter *meter = (allocator_meter *)opaque;
    size_t *raw = (size_t *)malloc(size + 2 * sizeof(size_t));
    if (!raw) return NULL;
    raw[0] = size;
    meter->live_bytes += size;
    if (meter->live_bytes > meter->peak_bytes) meter->peak_bytes = meter->live_bytes;
    return raw + 2;
}

static void qjs_free(void *opaque, void *pointer)
{
    allocator_meter *meter = (allocator_meter *)opaque;
    if (!pointer) return;
    size_t *raw = (size_t *)pointer - 2;
    meter->live_bytes -= raw[0];
    free(raw);
}

static void *qjs_realloc(void *opaque, void *pointer, size_t size)
{
    allocator_meter *meter = (allocator_meter *)opaque;
    if (!pointer) return qjs_malloc(opaque, size);
    if (size == 0) {
        qjs_free(opaque, pointer);
        return NULL;
    }
    size_t *old_raw = (size_t *)pointer - 2;
    size_t old_size = old_raw[0];
    size_t *new_raw = (size_t *)realloc(old_raw, size + 2 * sizeof(size_t));
    if (!new_raw) return NULL;
    new_raw[0] = size;
    meter->live_bytes = meter->live_bytes - old_size + size;
    if (meter->live_bytes > meter->peak_bytes) meter->peak_bytes = meter->live_bytes;
    return new_raw + 2;
}

static const JSMallocFunctions qjs_allocator = {
    .js_calloc = qjs_calloc,
    .js_malloc = qjs_malloc,
    .js_free = qjs_free,
    .js_realloc = qjs_realloc,
    .js_malloc_usable_size = qjs_usable_size,
};

static char *read_file_text(const char *path, size_t *length_out)
{
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    char *text = (char *)malloc((size_t)size + 1);
    if (!text) {
        fclose(file);
        return NULL;
    }
    if (fread(text, 1, (size_t)size, file) != (size_t)size) {
        free(text);
        fclose(file);
        return NULL;
    }
    text[size] = '\0';
    fclose(file);
    *length_out = (size_t)size;
    return text;
}

static char *strip_export_keywords(const char *source, size_t length)
{
    char *output = (char *)malloc(length + 32);
    if (!output) return NULL;
    const char *prefix = "'use strict';\n";
    size_t written = strlen(prefix);
    memcpy(output, prefix, written);
    for (size_t i = 0; i < length;) {
        if ((i == 0 || source[i - 1] == '\n') &&
            i + 7 <= length && memcmp(source + i, "export ", 7) == 0) {
            i += 7;
            continue;
        }
        output[written++] = source[i++];
    }
    output[written] = '\0';
    return output;
}

static int run_ts_call(ta_tinyscript_session *session,
                       const ta_tinyscript_call_request *request,
                       double *number_out)
{
    if (ta_tinyscript_call(session, request) != TA_TINYSCRIPT_OK) return 0;
    ta_tinyscript_step step = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_YIELD;
    while ((status = ta_tinyscript_run(session, FUEL_SLICE, &step)) == TA_TINYSCRIPT_YIELD) {
    }
    if (status != TA_TINYSCRIPT_DONE) return 0;
    *number_out = step.number;
    return 1;
}

static int measure_tinyscript(const source_view *view, const rr_scenario *sc)
{
    ta_tinyscript_source sources[] = {{
        .name = {(const uint8_t *)"workload.js", 11},
        .text = {(const uint8_t *)view->source, view->source_length},
    }};
    ta_tinyscript_compile_result compiled = {
        .image = {image_storage, sizeof image_storage, 0},
    };
    ta_tinyscript_compile_request compile_req = {
        .sources = sources,
        .source_count = 1,
        .entry_source = 0,
        .workspace = {compile_workspace, sizeof compile_workspace, 0},
        .target = TA_TINYSCRIPT_TARGET_BYTECODE,
    };
    if (ta_tinyscript_compile(&compile_req, &compiled) != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "tinyscript compile failed: %s\n",
                compiled.diagnostic.message ? compiled.diagnostic.message : "unknown");
        return 0;
    }

    allocator_meter program_meter = {0};
    ta_tinyscript_program *program = NULL;
    if (ta_tinyscript_program_open(&(ta_tinyscript_program_request){
        .image = {compiled.image.data, compiled.image.length},
        .allocator = {&program_meter, tracked_allocate, tracked_release},
    }, &program, NULL) != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "tinyscript program_open failed\n");
        return 0;
    }

    allocator_meter session_meter = {0};
    ta_tinyscript_engine *engine = NULL;
    if (ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
        .workspace = {engine_workspace, sizeof engine_workspace, 0},
        .allocator = {&session_meter, tracked_allocate, tracked_release},
        .host_packet = {host_packet, sizeof host_packet, 0},
        .host_scratch = {host_scratch, sizeof host_scratch, 0},
    }, &engine) != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "tinyscript engine_open failed\n");
        ta_tinyscript_program_close(program);
        return 0;
    }

    ta_tinyscript_session **sessions = (ta_tinyscript_session **)calloc(sc->sessions, sizeof(*sessions));
    if (!sessions) {
        fprintf(stderr, "tinyscript OOM allocating session table\n");
        return 0;
    }

    uint64_t base_bytes = (uint64_t)program_meter.live_bytes + ENGINE_WORKSPACE_BYTES;

    for (uint32_t i = 0; i < sc->sessions; ++i) {
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){
            .program = program,
            .engine = engine,
            .workspace = {NULL, SESSION_HEAP_CAP_BYTES, 0},
        }, &sessions[i]) != TA_TINYSCRIPT_OK) {
            fprintf(stderr, "tinyscript session_open failed at %u\n", i);
            return 0;
        }
        ta_tinyscript_value seed_arg = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = (double)(i + 1)};
        double ignored = 0;
        if (!run_ts_call(sessions[i], &(ta_tinyscript_call_request){
            .name = {(const uint8_t *)"init", 4},
            .values = &seed_arg,
            .argument_count = 1,
        }, &ignored)) {
            fprintf(stderr, "tinyscript init failed at %u\n", i);
            return 0;
        }
    }

    for (uint32_t s = 0; s < sc->warmup_sweeps; ++s) {
        for (uint32_t i = 0; i < sc->sessions; ++i) {
            ta_tinyscript_value arg = {
                .kind = TA_TINYSCRIPT_NUMBER_VALUE,
                .number = (double)(17 + ((s + i) % 29)),
            };
            double out = 0;
            if (!run_ts_call(sessions[i], &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)"tick", 4},
                .values = &arg,
                .argument_count = 1,
            }, &out)) {
                fprintf(stderr, "tinyscript warmup tick failed\n");
                return 0;
            }
        }
    }

    uint64_t checksum = 0;
    uint64_t t0 = now_ns();
    for (uint32_t s = 0; s < sc->measure_sweeps; ++s) {
        for (uint32_t i = 0; i < sc->sessions; ++i) {
            ta_tinyscript_value arg = {
                .kind = TA_TINYSCRIPT_NUMBER_VALUE,
                .number = (double)(17 + ((sc->warmup_sweeps + s + i) % 29)),
            };
            double out = 0;
            if (!run_ts_call(sessions[i], &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)"tick", 4},
                .values = &arg,
                .argument_count = 1,
            }, &out)) {
                fprintf(stderr, "tinyscript measure tick failed\n");
                return 0;
            }
            checksum += (uint64_t)out;
        }
    }
    uint64_t elapsed_ns = now_ns() - t0;
    uint64_t live_bytes = (uint64_t)session_meter.live_bytes;
    uint64_t rss_bytes = read_rss_bytes();
    uint64_t total_events = (uint64_t)sc->sessions * (uint64_t)sc->measure_sweeps;
    double us_per_event = ((double)elapsed_ns / 1000.0) / (double)total_events;

    for (uint32_t i = 0; i < sc->sessions; ++i) {
        ta_tinyscript_session_close(sessions[i]);
    }
    free(sessions);
    ta_tinyscript_engine_close(engine);
    ta_tinyscript_program_close(program);

    printf("{\"engine\":\"tinyscript\",\"scenario\":\"%s\",\"sessions\":%u,\"sweeps\":%u,"
           "\"events\":%llu,\"checksum\":%llu,\"baseBytes\":%llu,\"sessionsLiveBytes\":%llu,"
           "\"rssBytes\":%llu,\"elapsedNs\":%llu,\"usPerEvent\":%.4f}\n",
           sc->name, sc->sessions, sc->measure_sweeps,
           (unsigned long long)total_events, (unsigned long long)checksum,
           (unsigned long long)base_bytes, (unsigned long long)live_bytes,
           (unsigned long long)rss_bytes,
           (unsigned long long)elapsed_ns, us_per_event);
    return 1;
}

static int run_quickjs_number(JSContext *context, const quickjs_call *call, double *number_out)
{
    JSValue global = JS_GetGlobalObject(context);
    JSValue function = JS_GetPropertyStr(context, global, call->name);
    JSValue result = JS_Call(context, function, JS_UNDEFINED,
                             call->argument_count, (JSValue *)call->arguments);
    int ok = !JS_IsException(result) && JS_ToFloat64(context, number_out, result) == 0;
    JS_FreeValue(context, result);
    JS_FreeValue(context, function);
    JS_FreeValue(context, global);
    return ok;
}

static int measure_quickjs(const source_view *script, const rr_scenario *sc)
{
    allocator_meter meter = {0};
    quickjs_instance *instances = (quickjs_instance *)calloc(sc->sessions, sizeof(*instances));
    if (!instances) return 0;

    for (uint32_t i = 0; i < sc->sessions; ++i) {
        JSRuntime *rt = JS_NewRuntime2(&qjs_allocator, &meter);
        JSContext *ctx = JS_NewContext(rt);
        JSValue ev = JS_Eval(ctx, script->source, script->source_length, "workload.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(ev)) {
            fprintf(stderr, "quickjs-ng eval failed\n");
            JS_FreeValue(ctx, ev);
            return 0;
        }
        JS_FreeValue(ctx, ev);

        JSValue seed = JS_NewInt32(ctx, (int32_t)(i + 1));
        double ignored = 0;
        if (!run_quickjs_number(ctx, &(quickjs_call){"init", &seed, 1}, &ignored)) {
            fprintf(stderr, "quickjs-ng init failed\n");
            return 0;
        }
        JSValue global = JS_GetGlobalObject(ctx);
        JSValue tick_fn = JS_GetPropertyStr(ctx, global, "tick");
        JS_FreeValue(ctx, global);
        JS_RunGC(rt);

        instances[i].runtime = rt;
        instances[i].context = ctx;
        instances[i].tick_fn = tick_fn;
    }

    for (uint32_t s = 0; s < sc->warmup_sweeps; ++s) {
        for (uint32_t i = 0; i < sc->sessions; ++i) {
            JSContext *ctx = instances[i].context;
            JSValue arg = JS_NewInt32(ctx, (int32_t)(17 + ((s + i) % 29)));
            JSValue res = JS_Call(ctx, instances[i].tick_fn, JS_UNDEFINED, 1, &arg);
            if (JS_IsException(res)) {
                fprintf(stderr, "quickjs-ng warmup tick failed\n");
                return 0;
            }
            JS_FreeValue(ctx, res);
        }
    }

    uint64_t checksum = 0;
    uint64_t t0 = now_ns();
    for (uint32_t s = 0; s < sc->measure_sweeps; ++s) {
        for (uint32_t i = 0; i < sc->sessions; ++i) {
            JSContext *ctx = instances[i].context;
            JSValue arg = JS_NewInt32(ctx, (int32_t)(17 + ((sc->warmup_sweeps + s + i) % 29)));
            JSValue res = JS_Call(ctx, instances[i].tick_fn, JS_UNDEFINED, 1, &arg);
            double out = 0;
            if (JS_IsException(res) || JS_ToFloat64(ctx, &out, res) != 0) {
                fprintf(stderr, "quickjs-ng measure tick failed\n");
                return 0;
            }
            JS_FreeValue(ctx, res);
            checksum += (uint64_t)out;
        }
    }
    uint64_t elapsed_ns = now_ns() - t0;

    for (uint32_t i = 0; i < sc->sessions; ++i) {
        JS_RunGC(instances[i].runtime);
    }
    uint64_t live_bytes = (uint64_t)meter.live_bytes;
    uint64_t rss_bytes = read_rss_bytes();
    uint64_t total_events = (uint64_t)sc->sessions * (uint64_t)sc->measure_sweeps;
    double us_per_event = ((double)elapsed_ns / 1000.0) / (double)total_events;

    for (uint32_t i = 0; i < sc->sessions; ++i) {
        JS_FreeValue(instances[i].context, instances[i].tick_fn);
        JS_FreeContext(instances[i].context);
        JS_FreeRuntime(instances[i].runtime);
    }
    free(instances);

    printf("{\"engine\":\"quickjs-ng\",\"scenario\":\"%s\",\"sessions\":%u,\"sweeps\":%u,"
           "\"events\":%llu,\"checksum\":%llu,\"baseBytes\":0,\"sessionsLiveBytes\":%llu,"
           "\"rssBytes\":%llu,\"elapsedNs\":%llu,\"usPerEvent\":%.4f}\n",
           sc->name, sc->sessions, sc->measure_sweeps,
           (unsigned long long)total_events, (unsigned long long)checksum,
           (unsigned long long)live_bytes, (unsigned long long)rss_bytes,
           (unsigned long long)elapsed_ns, us_per_event);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s WORKLOAD_JS\n", argv[0]);
        return 2;
    }
    size_t source_length = 0;
    char *source = read_file_text(argv[1], &source_length);
    if (!source) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    char *script = strip_export_keywords(source, source_length);
    if (!script) {
        free(source);
        return 2;
    }

    source_view ts_view = {source, source_length};
    source_view qjs_view = {script, strlen(script)};

    const rr_scenario ts_100 = {"rr-100", 100, 2, 10};
    const rr_scenario ts_100k = {"rr-100k", 100000, 1, 2};
    const rr_scenario ts_1m = {"rr-1m", 1000000, 1, 1};
    const rr_scenario qjs_100 = {"rr-100", 100, 2, 10};
    const rr_scenario qjs_1k = {"rr-1k", 1000, 2, 20};

    int ok = measure_tinyscript(&ts_view, &ts_100) &&
             measure_tinyscript(&ts_view, &ts_100k) &&
             measure_tinyscript(&ts_view, &ts_1m) &&
             measure_quickjs(&qjs_view, &qjs_100) &&
             measure_quickjs(&qjs_view, &qjs_1k);

    free(script);
    free(source);
    return ok ? 0 : 1;
}
