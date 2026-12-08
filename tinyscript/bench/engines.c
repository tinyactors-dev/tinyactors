#define _POSIX_C_SOURCE 200809L
#include "tinyscript.h"
#include "quickjs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef TA_BENCH_PEER
#define TA_BENCH_PEER "QuickJS-ng"
#endif

enum { COMPILE_BYTES = 16 * 1024 * 1024, RUN_BYTES = 512 * 1024, MEASUREMENTS = 11 };

typedef struct {
    ta_tinyscript_program *module;
    ta_tinyscript_engine *engine;
    ta_tinyscript_buffer workspace;
} tinyscript;

typedef struct {
    JSContext *context;
    JSValue function;
} quickjs;

static double seconds(void)
{
    struct timespec time;
    if (clock_gettime(CLOCK_MONOTONIC, &time) != 0) exit(1);
    return (double)time.tv_sec + (double)time.tv_nsec / 1e9;
}

enum { CLOSE_AT_YIELD = 10000 };

/* What the count-th resume sends: a next with a number, then a return that closes the generator. */
typedef struct { uint32_t kind; double number; } generator_resume;

static generator_resume generator_input(uint32_t count)
{
    if (count > CLOSE_AT_YIELD + 1u) exit(1);
    if (count == CLOSE_AT_YIELD) return (generator_resume){TA_TINYSCRIPT_RETURN, 73};
    return (generator_resume){TA_TINYSCRIPT_NEXT, (double)(count % 7u + 1u)};
}

static double collect_tinyscript(ta_tinyscript_session *invocation, ta_tinyscript_step outcome)
{
    uint32_t count = 0;
    double sum = 0;
    ta_tinyscript_status status = TA_TINYSCRIPT_SUSPENDED;
    while (status == TA_TINYSCRIPT_SUSPENDED) {
        sum += outcome.number;
        generator_resume input = generator_input(++count);
        const ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_NUMBER_VALUE, .number = input.number};
        const ta_tinyscript_resume_request resume = {.kind = input.kind, .request = outcome.request, .value = &value};
        if (ta_tinyscript_resume(invocation, &resume) != TA_TINYSCRIPT_OK) exit(1);
        status = ta_tinyscript_run(invocation, UINT64_C(100000000), &outcome);
    }
    if (count != CLOSE_AT_YIELD + 1u || status != TA_TINYSCRIPT_DONE || !outcome.has_result) exit(1);
    return sum + outcome.number;
}

static double collect_quickjs(JSContext *context, JSValue generator)
{
    JSValue next = JS_GetPropertyStr(context, generator, "next");
    JSValue close = JS_GetPropertyStr(context, generator, "return");
    JSAtom done_key = JS_NewAtom(context, "done");
    JSAtom value_key = JS_NewAtom(context, "value");
    JSValue result = JS_Call(context, next, generator, 0, NULL);
    uint32_t count = 0;
    double sum = 0;
    for (;;) {
        if (JS_IsException(result)) exit(1);
        JSValue done = JS_GetProperty(context, result, done_key);
        JSValue value = JS_GetProperty(context, result, value_key);
        int finished = JS_ToBool(context, done);
        double number;
        if (finished < 0 || JS_ToFloat64(context, &number, value) < 0) exit(1);
        JS_FreeValue(context, done);
        JS_FreeValue(context, value);
        JS_FreeValue(context, result);
        sum += number;
        if (finished) break;
        generator_resume input = generator_input(++count);
        JSValue arg = JS_NewFloat64(context, input.number);
        result = JS_Call(context, input.kind == TA_TINYSCRIPT_RETURN ? close : next, generator, 1, &arg);
        JS_FreeValue(context, arg);
    }
    if (count != CLOSE_AT_YIELD + 1u) exit(1);
    JS_FreeAtom(context, done_key);
    JS_FreeAtom(context, value_key);
    JS_FreeValue(context, next);
    JS_FreeValue(context, close);
    return sum;
}

__attribute__((noinline)) static double run_tinyscript(tinyscript *engine)
{
    static const uint8_t main_name[] = "main";
    ta_tinyscript_session *invocation;
    if (ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = engine->module,
            .engine = engine->engine, .workspace = engine->workspace}, &invocation) != TA_TINYSCRIPT_OK ||
        ta_tinyscript_call(invocation, &(ta_tinyscript_call_request){.name = {main_name, sizeof main_name - 1}}) !=
            TA_TINYSCRIPT_OK) exit(1);
    ta_tinyscript_step outcome;
    ta_tinyscript_status status = ta_tinyscript_run(invocation, UINT64_C(100000000), &outcome);
    double result;
    if (status == TA_TINYSCRIPT_SUSPENDED) result = collect_tinyscript(invocation, outcome);
    else {
        if (status != TA_TINYSCRIPT_DONE) exit(1);
        ta_tinyscript_buffer storage = {0};
        ta_tinyscript_value value;
        if (ta_tinyscript_read_result(invocation, &storage, &value) != TA_TINYSCRIPT_OK ||
            value.kind != TA_TINYSCRIPT_NUMBER_VALUE) exit(1);
        result = value.number;
    }
    ta_tinyscript_session_close(invocation);
    return result;
}

__attribute__((noinline)) static double run_quickjs(quickjs *engine)
{
    double value;
    JSValue result = JS_Call(engine->context, engine->function, JS_UNDEFINED, 0, NULL);
    if (JS_IsException(result)) exit(1);
    if (JS_IsObject(result)) value = collect_quickjs(engine->context, result);
    else if (JS_ToFloat64(engine->context, &value, result) < 0) exit(1);
    JS_FreeValue(engine->context, result);
    return value;
}

static unsigned char *read_source(const char *path, size_t *length)
{
    FILE *file = fopen(path, "rb");
    if (file == NULL || fseek(file, 0, SEEK_END) != 0) exit(1);
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) exit(1);
    *length = (size_t)size;
    unsigned char *source = malloc(*length + 1);
    if (source == NULL || fread(source, 1, *length, file) != *length) exit(1);
    source[*length] = 0;
    fclose(file);
    return source;
}

static int sort_double(const void *left, const void *right)
{
    double a = *(const double *)left;
    double b = *(const double *)right;
    return (a > b) - (a < b);
}

static double measure(tinyscript *engine, quickjs *reference, double expected)
{
    double actual = engine != NULL ? run_tinyscript(engine) : run_quickjs(reference);
    if (actual != expected) {
        fprintf(stderr, "result mismatch: %.17g != %.17g\n", actual, expected);
        exit(1);
    }
    double start = seconds();
    actual = engine != NULL ? run_tinyscript(engine) : run_quickjs(reference);
    double elapsed = seconds() - start;
    if (actual != expected) exit(1);
    return elapsed * 1000;
}

int main(int count, char **arguments)
{
    if (count != 2 && count != 3) return 1;
    const char *profile = count == 3 ? arguments[2] : NULL;
    if (profile != NULL && strcmp(profile, "tinyscript") != 0 && strcmp(profile, "quickjs") != 0)
        return 1;
    size_t length;
    unsigned char *source = read_source(arguments[1], &length);
    const ta_tinyscript_source input = {
        {(const uint8_t *)arguments[1], strlen(arguments[1])}, {source, length},
    };
    void *scratch = malloc(COMPILE_BYTES);
    void *image = malloc(RUN_BYTES);
    void *module_memory = malloc(RUN_BYTES);
    void *invocation_memory = malloc(RUN_BYTES);
    if (!scratch || !image || !module_memory || !invocation_memory) return 1;
    const ta_tinyscript_compile_request request = {
        .sources = &input, .source_count = 1, .workspace = {scratch, COMPILE_BYTES, 0},
    };
    ta_tinyscript_compile_result compiled = {.image = {image, RUN_BYTES, 0}};
    /* A workload Tinyscript refuses is still timed on the peer, and the
     * refusal printed, so a report shows both (mise run bench:report). */
    double begin = seconds();
    ta_tinyscript_status status = ta_tinyscript_compile(&request, &compiled);
    double tinyscript_compile = (seconds() - begin) * 1000;
    double tinyscript_prepare = 0;
    tinyscript engine = {.workspace = {invocation_memory, RUN_BYTES, 0}};
    if (status == TA_TINYSCRIPT_OK) {
        ta_tinyscript_program_request prepare = {
            .image = {image, compiled.image.length}, .workspace = {module_memory, RUN_BYTES, 0},
        };
        begin = seconds();
        status = ta_tinyscript_program_open(&prepare, &engine.module, NULL);
        tinyscript_prepare = (seconds() - begin) * 1000;
        static uint8_t engine_memory[RUN_BYTES];
        if (status == TA_TINYSCRIPT_OK)
            status = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
                .workspace = {engine_memory, sizeof engine_memory, 0}}, &engine.engine);
    }

    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = runtime == NULL ? NULL : JS_NewContext(runtime);
    if (context == NULL) return 1;
    begin = seconds();
    JSValue module = JS_Eval(context, (const char *)source, length, arguments[1],
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(module)) return 1;
    double quickjs_compile = (seconds() - begin) * 1000;
    begin = seconds();
    JSValue loaded = JS_EvalFunction(context, JS_DupValue(context, module));
    if (JS_IsException(loaded)) return 1;
    JSValue namespace = JS_GetModuleNamespace(context, JS_VALUE_GET_PTR(module));
    JSValue main_function = JS_GetPropertyStr(context, namespace, "main");
    double quickjs_prepare = (seconds() - begin) * 1000;
    quickjs reference = {context, main_function};
    if (profile != NULL && strcmp(profile, "tinyscript") == 0 && status != TA_TINYSCRIPT_OK) return 1;
    if (profile != NULL) {
        double result = strcmp(profile, "tinyscript") == 0 ? run_tinyscript(&engine) : run_quickjs(&reference);
        printf("%.17g\n", result);
        JS_FreeValue(context, main_function);
        JS_FreeValue(context, namespace);
        JS_FreeValue(context, loaded);
        JS_FreeValue(context, module);
        JS_FreeContext(context);
        JS_FreeRuntime(runtime);
        free(invocation_memory);
        free(module_memory);
        free(image);
        free(scratch);
        free(source);
        return 0;
    }
    double expected = run_quickjs(&reference);
    if (status != TA_TINYSCRIPT_OK) {
        double quickjs_times[MEASUREMENTS];
        for (size_t sample = 0; sample < MEASUREMENTS; ++sample) quickjs_times[sample] = measure(NULL, &reference, expected);
        qsort(quickjs_times, MEASUREMENTS, sizeof(double), sort_double);
        printf("%s (result %.17g)\n", arguments[1], expected);
        printf("Tinyscript refused the workload (status %d)\n", (int)status);
        printf(TA_BENCH_PEER " compile %.3f ms, prepare %.3f ms, run %.3f ms\n",
               quickjs_compile, quickjs_prepare, quickjs_times[MEASUREMENTS / 2]);
        return 1;
    }
    double tinyscript_times[MEASUREMENTS];
    double quickjs_times[MEASUREMENTS];
    for (size_t sample = 0; sample < MEASUREMENTS; ++sample) {
        if (sample % 2 == 0) {
            tinyscript_times[sample] = measure(&engine, NULL, expected);
            quickjs_times[sample] = measure(NULL, &reference, expected);
        } else {
            quickjs_times[sample] = measure(NULL, &reference, expected);
            tinyscript_times[sample] = measure(&engine, NULL, expected);
        }
    }
    qsort(tinyscript_times, MEASUREMENTS, sizeof(double), sort_double);
    qsort(quickjs_times, MEASUREMENTS, sizeof(double), sort_double);
    double tinyscript_run = tinyscript_times[MEASUREMENTS / 2];
    double quickjs_run = quickjs_times[MEASUREMENTS / 2];
    printf("%s (result %.17g)\n", arguments[1], expected);
    printf("Tinyscript compile %.3f ms, prepare %.3f ms, run %.3f ms\n",
           tinyscript_compile, tinyscript_prepare, tinyscript_run);
    printf(TA_BENCH_PEER " compile %.3f ms, prepare %.3f ms, run %.3f ms\n",
           quickjs_compile, quickjs_prepare, quickjs_run);
    printf(TA_BENCH_PEER " / Tinyscript warm speed ratio %.2fx\n", quickjs_run / tinyscript_run);
    JS_FreeValue(context, main_function);
    JS_FreeValue(context, namespace);
    JS_FreeValue(context, loaded);
    JS_FreeValue(context, module);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    free(invocation_memory);
    free(module_memory);
    free(image);
    free(scratch);
    free(source);
    return 0;
}
