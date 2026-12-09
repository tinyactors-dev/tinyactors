#define _POSIX_C_SOURCE 200112L
#include "tinyscript.h"
#include "quickjs.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    COMPILE_WORKSPACE_BYTES = 8u << 20,
    IMAGE_CAPACITY_BYTES = 256u << 10,
    PROGRAM_WORKSPACE_BYTES = 256u << 10,
    ENGINE_WORKSPACE_BYTES = 256u << 10,
    HOST_PACKET_BYTES = 4096,
    HOST_SCRATCH_BYTES = 16384,
    SESSION_HEAP_CAP_BYTES = 32u << 20,
    MAX_SESSIONS = 128,
    FUEL_SLICE = 50000000
};

typedef struct {
    size_t live_bytes;
    size_t peak_bytes;
} allocator_meter;

typedef struct {
    const char *name;
    uint32_t session_count;
    uint32_t record_count;
} scenario_spec;

typedef struct {
    const char *source;
    size_t source_length;
    const char *offload_dir;
} tinyscript_run_input;

typedef struct {
    uint64_t checksum;
    uint64_t logical_bytes;
    uint64_t base_bytes;
    uint64_t live_bytes;
    uint64_t peak_bytes;
    uint64_t offload_raw_bytes;
} scenario_measurement;

static const scenario_spec scenarios[] = {
    {"idle-100", 100, 0},
    {"5mb-100", 100, 340},
    {"5mb-10", 10, 3400},
};

static uint8_t compile_workspace[COMPILE_WORKSPACE_BYTES];
static uint8_t image_storage[IMAGE_CAPACITY_BYTES];
static uint8_t engine_workspace[ENGINE_WORKSPACE_BYTES];
static uint8_t host_packet[HOST_PACKET_BYTES];
static uint8_t host_scratch[HOST_SCRATCH_BYTES];

static void *tracked_allocate(void *context, size_t size, size_t alignment)
{
    allocator_meter *meter = (allocator_meter *)context;
    void *pointer = NULL;
    size_t actual_alignment = alignment < sizeof(void *) ? sizeof(void *) : alignment;
    if (posix_memalign(&pointer, actual_alignment, size) != 0) return NULL;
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
    for (size_t index = 0; index < length;) {
        if ((index == 0 || source[index - 1] == '\n') &&
            index + 7 <= length && memcmp(source + index, "export ", 7) == 0) {
            index += 7;
            continue;
        }
        output[written++] = source[index++];
    }
    output[written] = '\0';
    return output;
}

static int run_tinyscript_call(ta_tinyscript_session *session,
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

static int measure_tinyscript(const tinyscript_run_input *input,
                              const scenario_spec *scenario)
{
    ta_tinyscript_source sources[] = {{
        .name = {(const uint8_t *)"workload.js", 11},
        .text = {(const uint8_t *)input->source, input->source_length},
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

    ta_tinyscript_session *sessions[MAX_SESSIONS] = {0};
    scenario_measurement result = {0};
    result.base_bytes = program_meter.live_bytes + 92160; /* program + ~90 KiB engine base */

    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){
            .program = program,
            .engine = engine,
            .workspace = {NULL, SESSION_HEAP_CAP_BYTES, 0},
        }, &sessions[index]) != TA_TINYSCRIPT_OK) {
            fprintf(stderr, "tinyscript session_open %u failed\n", index);
            return 0;
        }
        ta_tinyscript_value init_args[2] = {
            {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = (double)scenario->record_count},
            {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = (double)(index + 1)},
        };
        double ignored = 0;
        if (!run_tinyscript_call(sessions[index], &(ta_tinyscript_call_request){
            .name = {(const uint8_t *)"init", 4},
            .values = init_args,
            .argument_count = 2,
        }, &ignored)) {
            fprintf(stderr, "tinyscript init failed at %u\n", index);
            return 0;
        }
        for (uint32_t round = 1; round <= 2; ++round) {
            ta_tinyscript_value arg = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = (double)round};
            double check = 0;
            if (!run_tinyscript_call(sessions[index], &(ta_tinyscript_call_request){
                .name = {(const uint8_t *)"mutate", 6},
                .values = &arg,
                .argument_count = 1,
            }, &check)) {
                fprintf(stderr, "tinyscript mutate failed at %u\n", index);
                return 0;
            }
            if (round == 2) result.checksum += (uint64_t)check;
        }
        double bytes = 0;
        if (!run_tinyscript_call(sessions[index], &(ta_tinyscript_call_request){
            .name = {(const uint8_t *)"payloadBytes", 12},
        }, &bytes)) {
            fprintf(stderr, "tinyscript payloadBytes failed\n");
            return 0;
        }
        result.logical_bytes += (uint64_t)bytes;
    }

    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        ta_tinyscript_collection stats = {0};
        if (ta_tinyscript_collect(sessions[index], &stats) != TA_TINYSCRIPT_OK) {
            fprintf(stderr, "tinyscript collect failed at %u\n", index);
            return 0;
        }
    }

    result.live_bytes = session_meter.live_bytes;
    result.peak_bytes = session_meter.peak_bytes;

    size_t offload_capacity = 4u << 20;
    uint8_t *offload_buffer = (uint8_t *)malloc(offload_capacity);
    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        ta_tinyscript_buffer output = {offload_buffer, offload_capacity, 0};
        ta_tinyscript_status status = ta_tinyscript_session_offload(sessions[index], NULL, &output);
        if (status == TA_TINYSCRIPT_LIMIT && output.length > offload_capacity) {
            offload_capacity = output.length + 4096;
            offload_buffer = (uint8_t *)realloc(offload_buffer, offload_capacity);
            output = (ta_tinyscript_buffer){offload_buffer, offload_capacity, 0};
            status = ta_tinyscript_session_offload(sessions[index], NULL, &output);
        }
        if (status != TA_TINYSCRIPT_OK) {
            fprintf(stderr, "tinyscript offload failed at %u: %d\n", index, status);
            free(offload_buffer);
            return 0;
        }
        if (input->offload_dir) {
            char path[512];
            snprintf(path, sizeof path, "%s/%s-%u.bin", input->offload_dir, scenario->name, index);
            FILE *blob_file = fopen(path, "wb");
            if (blob_file) {
                fwrite(output.data, 1, output.length, blob_file);
                fclose(blob_file);
            }
        }
        result.offload_raw_bytes += output.length;
    }
    free(offload_buffer);

    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        ta_tinyscript_session_close(sessions[index]);
    }
    ta_tinyscript_engine_close(engine);
    ta_tinyscript_program_close(program);

    printf("{\"engine\":\"tinyscript\",\"scenario\":\"%s\",\"sessions\":%u,\"records\":%u,"
           "\"checksum\":%llu,\"logicalBytes\":%llu,\"baseBytes\":%llu,"
           "\"sessionsLiveBytes\":%llu,\"sessionsPeakBytes\":%llu,\"offloadRawBytes\":%llu}\n",
           scenario->name, scenario->session_count, scenario->record_count,
           (unsigned long long)result.checksum,
           (unsigned long long)result.logical_bytes,
           (unsigned long long)result.base_bytes,
           (unsigned long long)result.live_bytes,
           (unsigned long long)result.peak_bytes,
           (unsigned long long)result.offload_raw_bytes);
    return 1;
}

typedef struct {
    const char *name;
    const JSValue *arguments;
    int argument_count;
} quickjs_call;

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

typedef struct {
    JSRuntime *runtime;
    JSContext *context;
} quickjs_session;

static int measure_quickjs(const char *script, size_t script_length,
                           const scenario_spec *scenario)
{
    allocator_meter meter = {0};
    quickjs_session sessions[MAX_SESSIONS] = {0};
    scenario_measurement result = {0};

    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        JSRuntime *runtime = JS_NewRuntime2(&qjs_allocator, &meter);
        JSContext *context = JS_NewContext(runtime);
        sessions[index].runtime = runtime;
        sessions[index].context = context;

        JSValue eval_result = JS_Eval(context, script, script_length, "workload.js", JS_EVAL_TYPE_GLOBAL);
        if (JS_IsException(eval_result)) {
            fprintf(stderr, "quickjs-ng eval failed\n");
            JS_FreeValue(context, eval_result);
            return 0;
        }
        JS_FreeValue(context, eval_result);

        JSValue init_arguments[2] = {
            JS_NewInt32(context, (int32_t)scenario->record_count),
            JS_NewInt32(context, (int32_t)(index + 1)),
        };
        double ignored = 0;
        if (!run_quickjs_number(context, &(quickjs_call){"init", init_arguments, 2}, &ignored)) {
            fprintf(stderr, "quickjs-ng init failed\n");
            return 0;
        }
        for (uint32_t round = 1; round <= 2; ++round) {
            JSValue argument = JS_NewInt32(context, (int32_t)round);
            double check = 0;
            if (!run_quickjs_number(context, &(quickjs_call){"mutate", &argument, 1}, &check)) {
                fprintf(stderr, "quickjs-ng mutate failed\n");
                return 0;
            }
            if (round == 2) result.checksum += (uint64_t)check;
        }
        double bytes = 0;
        if (!run_quickjs_number(context, &(quickjs_call){"payloadBytes", NULL, 0}, &bytes)) {
            fprintf(stderr, "quickjs-ng payloadBytes failed\n");
            return 0;
        }
        result.logical_bytes += (uint64_t)bytes;
        JS_RunGC(runtime);
    }

    result.live_bytes = meter.live_bytes;
    result.peak_bytes = meter.peak_bytes;

    for (uint32_t index = 0; index < scenario->session_count; ++index) {
        JS_FreeContext(sessions[index].context);
        JS_FreeRuntime(sessions[index].runtime);
    }

    printf("{\"engine\":\"quickjs-ng\",\"scenario\":\"%s\",\"sessions\":%u,\"records\":%u,"
           "\"checksum\":%llu,\"logicalBytes\":%llu,\"baseBytes\":0,"
           "\"sessionsLiveBytes\":%llu,\"sessionsPeakBytes\":%llu,\"offloadRawBytes\":0}\n",
           scenario->name, scenario->session_count, scenario->record_count,
           (unsigned long long)result.checksum,
           (unsigned long long)result.logical_bytes,
           (unsigned long long)result.live_bytes,
           (unsigned long long)result.peak_bytes);
    return 1;
}

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "usage: %s WORKLOAD_JS [OFFLOAD_DIR]\n", argv[0]);
        return 2;
    }
    size_t source_length = 0;
    char *source = read_file_text(argv[1], &source_length);
    if (!source) {
        fprintf(stderr, "cannot read %s\n", argv[1]);
        return 2;
    }
    const char *offload_dir = argc == 3 ? argv[2] : NULL;
    char *script = strip_export_keywords(source, source_length);
    size_t script_length = strlen(script);

    tinyscript_run_input tinyscript_input = {source, source_length, offload_dir};
    size_t count = sizeof scenarios / sizeof scenarios[0];
    for (size_t index = 0; index < count; ++index) {
        if (!measure_tinyscript(&tinyscript_input, &scenarios[index])) return 1;
        if (!measure_quickjs(script, script_length, &scenarios[index])) return 1;
    }

    free(script);
    free(source);
    return 0;
}
