/* Warm-call C11 benchmark harness for tinyscript native bytecode (.tsb).
 * Measures 11 calls to exported main() after 2 unmeasured warmups using
 * CLOCK_MONOTONIC, printing JSON with the verified checksum and median ms. */
#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
    WARMUP_CALLS = 2,
    TIMED_CALLS = 11,
    MEDIAN_INDEX = 5,
    PROGRAM_EXTRA_BYTES = 4 << 20,
    ENGINE_BYTES = 4 << 20,
    COMPILE_CACHE_BYTES = 16 << 20,
    HOST_BUFFER_BYTES = 64 << 10,
};

static const uint64_t SLICE_FUEL = 500000000ULL;

static void *host_allocate(void *context, size_t size, size_t align)
{
    (void)context;
    size_t actual_align = align < sizeof(void *) ? sizeof(void *) : align;
    void *pointer = NULL;
    if (posix_memalign(&pointer, actual_align, size ? size : 1) != 0) return NULL;
    return pointer;
}

static void host_release(void *context, void *pointer, size_t size)
{
    (void)context;
    (void)size;
    free(pointer);
}

static int compare_doubles(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}

static double monotonic_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1e6;
}

static size_t encode_f64_reply(uint8_t *out, uint64_t request_id, double value)
{
    size_t pos = 0;
    out[pos++] = 0x83;
    out[pos++] = 0x02;
    if (request_id < 24) {
        out[pos++] = (uint8_t)request_id;
    } else if (request_id < 256) {
        out[pos++] = 0x18;
        out[pos++] = (uint8_t)request_id;
    } else if (request_id < 65536) {
        out[pos++] = 0x19;
        out[pos++] = (uint8_t)(request_id >> 8);
        out[pos++] = (uint8_t)(request_id & 0xff);
    } else {
        out[pos++] = 0x1a;
        out[pos++] = (uint8_t)(request_id >> 24);
        out[pos++] = (uint8_t)((request_id >> 16) & 0xff);
        out[pos++] = (uint8_t)((request_id >> 8) & 0xff);
        out[pos++] = (uint8_t)(request_id & 0xff);
    }
    uint64_t bits = 0;
    memcpy(&bits, &value, sizeof(bits));
    out[pos++] = 0xfb;
    for (int shift = 56; shift >= 0; shift -= 8) {
        out[pos++] = (uint8_t)((bits >> shift) & 0xff);
    }
    return pos;
}

static double canned_effect_value(ta_tinyscript_bytes message)
{
    if (!message.data || message.length == 0) return 0.0;
    for (size_t i = 0; i + 9 <= message.length; i++) {
        if (memcmp(message.data + i, "clock.now", 9) == 0) return 1700000000000.0;
        if (i + 11 <= message.length && memcmp(message.data + i, "random.next", 11) == 0) {
            return 0.42;
        }
    }
    return 0.0;
}

static ta_tinyscript_status run_to_done(ta_tinyscript_session *session, ta_tinyscript_step *step)
{
    for (;;) {
        ta_tinyscript_status status = ta_tinyscript_run(session, SLICE_FUEL, step);
        if (status == TA_TINYSCRIPT_YIELD || status == TA_TINYSCRIPT_NOTIFY) continue;
        if (status == TA_TINYSCRIPT_EFFECT) {
            uint8_t reply[32];
            size_t len = encode_f64_reply(reply, step->request, canned_effect_value(step->message));
            ta_tinyscript_status reply_status =
                ta_tinyscript_reply(session, (ta_tinyscript_bytes){reply, len});
            if (reply_status != TA_TINYSCRIPT_OK) return reply_status;
            continue;
        }
        return status;
    }
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: native FILE.tsb\n");
        return 2;
    }
    FILE *file = fopen(argv[1], "rb");
    if (!file) {
        perror("fopen");
        return 2;
    }
    fseek(file, 0, SEEK_END);
    long length = ftell(file);
    fseek(file, 0, SEEK_SET);
    uint8_t *image = length > 0 ? malloc((size_t)length) : NULL;
    if (!image || fread(image, 1, (size_t)length, file) != (size_t)length) {
        fprintf(stderr, "cannot read image\n");
        fclose(file);
        free(image);
        return 2;
    }
    fclose(file);

    ta_tinyscript_allocator allocator = {
        .context = NULL,
        .allocate = host_allocate,
        .release = host_release,
    };
    size_t program_cap = (size_t)length * 32 + (size_t)PROGRAM_EXTRA_BYTES;
    uint8_t *program_mem = malloc(program_cap);
    uint8_t *engine_mem = malloc(ENGINE_BYTES);
    uint8_t *packet_mem = malloc(HOST_BUFFER_BYTES);
    uint8_t *scratch_mem = malloc(HOST_BUFFER_BYTES);
    if (!program_mem || !engine_mem || !packet_mem || !scratch_mem) {
        fprintf(stderr, "out of memory\n");
        return 2;
    }

    ta_tinyscript_program *program = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_program_open(
        &(ta_tinyscript_program_request){
            .image = {image, (size_t)length},
            .workspace = {program_mem, program_cap, 0},
            .allocator = allocator,
        },
        &program, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "program_open failed (%d): %s\n", (int)status,
                diagnostic.message ? diagnostic.message : "");
        return 1;
    }

    ta_tinyscript_engine *engine = NULL;
    status = ta_tinyscript_engine_open(
        &(ta_tinyscript_engine_request){
            .workspace = {engine_mem, ENGINE_BYTES, 0},
            .allocator = allocator,
            .compile_cache_bytes = COMPILE_CACHE_BYTES,
            .host_packet = {packet_mem, HOST_BUFFER_BYTES, 0},
            .host_scratch = {scratch_mem, HOST_BUFFER_BYTES, 0},
        },
        &engine);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "engine_open failed (%d)\n", (int)status);
        return 1;
    }

    ta_tinyscript_session *session = NULL;
    status = ta_tinyscript_session_open(
        &(ta_tinyscript_session_request){
            .program = program,
            .engine = engine,
        },
        &session);
    if (status != TA_TINYSCRIPT_OK) {
        fprintf(stderr, "session_open failed (%d)\n", (int)status);
        return 1;
    }

    ta_tinyscript_step step = {0};
    status = ta_tinyscript_call(session, &(ta_tinyscript_call_request){.name = {NULL, 0}});
    if (status == TA_TINYSCRIPT_OK) status = run_to_done(session, &step);
    if (status != TA_TINYSCRIPT_DONE) {
        fprintf(stderr, "module start failed (%d)\n", (int)status);
        return 1;
    }
    ta_tinyscript_end_job(session);

    ta_tinyscript_call_request main_call = {.name = {(const uint8_t *)"main", 4}};
    double expected = 0.0;
    for (int w = 0; w < WARMUP_CALLS; w++) {
        status = ta_tinyscript_call(session, &main_call);
        if (status == TA_TINYSCRIPT_OK) status = run_to_done(session, &step);
        if (status != TA_TINYSCRIPT_DONE || !step.has_result) {
            fprintf(stderr, "warmup call %d failed (%d)\n", w, (int)status);
            return 1;
        }
        if (w == 0) expected = step.number;
        ta_tinyscript_end_job(session);
    }

    double times[TIMED_CALLS];
    for (int i = 0; i < TIMED_CALLS; i++) {
        double t0 = monotonic_ms();
        status = ta_tinyscript_call(session, &main_call);
        if (status == TA_TINYSCRIPT_OK) status = run_to_done(session, &step);
        double t1 = monotonic_ms();
        if (status != TA_TINYSCRIPT_DONE || !step.has_result || step.number != expected) {
            fprintf(stderr, "timed call %d failed (%d)\n", i, (int)status);
            return 1;
        }
        times[i] = t1 - t0;
        ta_tinyscript_end_job(session);
    }
    qsort(times, TIMED_CALLS, sizeof(double), compare_doubles);
    printf("{\"checksum\":\"%.0f\",\"medianMs\":%.3f,\"minMs\":%.3f}\n",
           expected, times[MEDIAN_INDEX], times[0]);
    return 0;
}
