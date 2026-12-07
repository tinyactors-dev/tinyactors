/* Replay a transcript on the vendored QuickJS-ng.
 *
 *   replay-quickjs DATA.cbor
 *
 * The same replay data as tests/replay.c, the same session and the same
 * shims: the program's modules are the JavaScript text compile.xq erased
 * the types from, "tinyscript:host" is a C module whose request answers
 * from the transcript, returning its value or throwing its error as
 * Tinyscript does a thrown reply (transcripts/thrown-quickjs.h), and
 * console.log (and warn and error, written as log is), Date.now, Math.random
 * and setTimeout's clock are the session's (transcripts/timers-quickjs.h),
 * and TextEncoder and TextDecoder, which QuickJS-ng lacks, are the
 * driver's (transcripts/encoding-quickjs.h). Callbacks take
 * the signatures QuickJS fixes. Exit status as tests/replay.c's. */
#define _GNU_SOURCE
#include "quickjs.h"
#include "transcripts/replay-data.h"
#include "transcripts/thrown-quickjs.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DEPTH_LIMIT = 64 };

typedef struct {
    session session;
    const replay *replay;
    bool aborted;
} driver;

static driver *state_of(JSContext *context)
{
    return JS_GetContextOpaque(context);
}

#include "transcripts/timers-quickjs.h"
#include "transcripts/encoding-quickjs.h"

/* --- JavaScript values and the transcript's --- */

typedef struct { JSContext *context; value *result; int depth; } conversion;

static bool from_javascript(const conversion *state, JSValueConst input);

static replay_bytes copy_string(JSContext *context, JSValueConst input)
{
    size_t length;
    const char *string = JS_ToCStringLen(context, &length, input);
    if (string == NULL) return (replay_bytes){0};
    uint8_t *copy = replay_allocate(length);
    memcpy(copy, string, length);
    JS_FreeCString(context, string);
    return (replay_bytes){copy, length};
}

static bool from_object(const conversion *state, JSValueConst input)
{
    JSContext *context = state->context;
    value *result = state->result;
    if (JS_IsArray(input)) {
        int64_t length;
        if (JS_GetLength(context, input, &length) < 0) return false;
        *result = (value){.kind = VALUE_ARRAY, .count = (size_t)length,
                          .items = replay_allocate((size_t)length * sizeof(value))};
        for (int64_t index = 0; index < length; ++index) {
            JSValue item = JS_GetPropertyInt64(context, input, index);
            conversion inner = {context, &result->items[index], state->depth + 1};
            bool good = !JS_IsException(item) && from_javascript(&inner, item);
            JS_FreeValue(context, item);
            if (!good) return false;
        }
        return true;
    }
    JSPropertyEnum *properties;
    uint32_t count;
    if (JS_GetOwnPropertyNames(context, &properties, &count, input, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0)
        return false;
    *result = (value){.kind = VALUE_MAP, .count = count, .items = replay_allocate(count * 2 * sizeof(value))};
    bool good = true;
    for (uint32_t index = 0; good && index < count; ++index) {
        JSValue key = JS_AtomToString(context, properties[index].atom);
        result->items[2 * index] = (value){.kind = VALUE_STRING, .bytes = copy_string(context, key)};
        JS_FreeValue(context, key);
        JSValue item = JS_GetProperty(context, input, properties[index].atom);
        conversion inner = {context, &result->items[2 * index + 1], state->depth + 1};
        good = !JS_IsException(item) && from_javascript(&inner, item);
        JS_FreeValue(context, item);
    }
    JS_FreePropertyEnum(context, properties, count);
    return good;
}

static bool from_javascript(const conversion *state, JSValueConst input)
{
    JSContext *context = state->context;
    value *result = state->result;
    *result = (value){0};
    if (state->depth > DEPTH_LIMIT) return false;
    if (JS_IsUndefined(input)) result->kind = VALUE_UNDEFINED;
    else if (JS_IsNull(input)) result->kind = VALUE_NULL;
    else if (JS_IsBool(input)) result->kind = JS_ToBool(context, input) ? VALUE_TRUE : VALUE_FALSE;
    else if (JS_IsNumber(input)) {
        result->kind = VALUE_NUMBER;
        if (JS_ToFloat64(context, &result->number, input) < 0) return false;
    } else if (JS_IsBigInt(input)) {
        return bigint_from_decimal(copy_string(context, input), result);
    } else if (JS_IsString(input)) {
        result->kind = VALUE_STRING;
        result->bytes = copy_string(context, input);
    } else if (JS_IsFunction(context, input) || !JS_IsObject(input)) {
        return false;
    } else if (JS_GetTypedArrayType(input) == JS_TYPED_ARRAY_UINT8) {
        size_t length;
        uint8_t *data = JS_GetUint8Array(context, &length, input);
        if (data == NULL) return false;
        uint8_t *copy = replay_allocate(length);
        memcpy(copy, data, length);
        *result = (value){.kind = VALUE_BYTES, .bytes = {copy, length}};
    } else return from_object(state, input);
    return true;
}

static JSValue to_javascript(JSContext *context, const value *input)
{
    switch (input->kind) {
    case VALUE_UNDEFINED: return JS_UNDEFINED;
    case VALUE_NULL: return JS_NULL;
    case VALUE_FALSE: return JS_FALSE;
    case VALUE_TRUE: return JS_TRUE;
    case VALUE_NUMBER: return JS_NewFloat64(context, input->number);
    case VALUE_STRING: return JS_NewStringLen(context, (const char *)input->bytes.data, input->bytes.length);
    case VALUE_BYTES: return JS_NewUint8ArrayCopy(context, input->bytes.data, input->bytes.length);
    case VALUE_BIGINT: {
        text digits = {0};
        bigint_decimal(&digits, input);
        JSValue global = JS_GetGlobalObject(context);
        JSValue constructor = JS_GetPropertyStr(context, global, "BigInt");
        JSValue argument = JS_NewStringLen(context, digits.data, digits.length);
        JSValue result = JS_Call(context, constructor, JS_UNDEFINED, 1, &argument);
        JS_FreeValue(context, argument);
        JS_FreeValue(context, constructor);
        JS_FreeValue(context, global);
        free(digits.data);
        return result;
    }
    case VALUE_ARRAY: {
        JSValue array = JS_NewArray(context);
        for (size_t index = 0; index < input->count; ++index)
            JS_SetPropertyUint32(context, array, (uint32_t)index, to_javascript(context, &input->items[index]));
        return array;
    }
    case VALUE_MAP: {
        JSValue object = JS_NewObject(context);
        for (size_t index = 0; index < input->count; ++index) {
            replay_bytes key = input->items[2 * index].bytes;
            JSAtom atom = JS_NewAtomLen(context, (const char *)key.data, key.length);
            JS_DefinePropertyValue(context, object, atom, to_javascript(context, &input->items[2 * index + 1]),
                                   JS_PROP_C_W_E);
            JS_FreeAtom(context, atom);
        }
        return object;
    }
    }
    return JS_UNDEFINED;
}

/* --- The host --- */

static JSValue host_request(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    driver *state = state_of(context);
    if (count < 2 || !JS_IsString(arguments[0]) || !JS_IsArray(arguments[1]))
        return JS_ThrowTypeError(context, "Host request requires a method name and an argument array");
    value call_arguments;
    conversion converting = {context, &call_arguments, 0};
    if (!from_javascript(&converting, arguments[1]) || call_arguments.kind != VALUE_ARRAY)
        return JS_ThrowTypeError(context, "Host request contains a value outside the CBOR data model");
    request_call call = {copy_string(context, arguments[0]), &call_arguments};
    const step *answer;
    if (!session_request(&state->session, &call, &answer)) {
        state->aborted = true;
        JS_ThrowInternalError(context, "the request differs from the transcript");
        JSValue exception = JS_GetException(context);
        JS_SetUncatchableError(context, exception);
        return JS_Throw(context, exception);
    }
    JSValue reply = to_javascript(context, &answer->reply);
    return answer->throws ? throw_reply(context, reply) : reply;
}

static int host_module(JSContext *context, JSModuleDef *module)
{
    return JS_SetModuleExport(context, module, "request",
                              JS_NewCFunction(context, host_request, "request", 2));
}

static JSValue console_log(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    text line = {0};
    for (int index = 0; index < count; ++index) {
        if (index) text_string(&line, " ");
        replay_bytes part = copy_string(context, arguments[index]);
        if (part.data == NULL) return JS_EXCEPTION;
        text_append(&line, (const char *)part.data, part.length);
    }
    value logged = {.kind = VALUE_STRING, .bytes = {(const uint8_t *)line.data, line.length}};
    session_log(&state_of(context)->session, &logged);
    free(line.data);
    return JS_UNDEFINED;
}

static JSValue clock_now(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self; (void)count; (void)arguments;
    return JS_NewFloat64(context, session_now(&state_of(context)->session));
}

static JSValue random_next(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self; (void)count; (void)arguments;
    return JS_NewFloat64(context, session_random(&state_of(context)->session));
}

typedef struct { const char *object, *name; JSCFunction *function; } global_function;

static void install(JSContext *context, const global_function *entry)
{
    const char *name = entry->name;
    JSValue global = JS_GetGlobalObject(context);
    JSValue object = JS_GetPropertyStr(context, global, entry->object);
    if (JS_IsUndefined(object)) {
        object = JS_NewObject(context);
        JS_SetPropertyStr(context, global, entry->object, JS_DupValue(context, object));
    }
    JS_SetPropertyStr(context, object, name, JS_NewCFunction(context, entry->function, name, 0));
    JS_FreeValue(context, object);
    JS_FreeValue(context, global);
}

/* --- Modules: the replay's flat names, and the host --- */

static char *normalize(JSContext *context, const char *base, const char *name, void *opaque)
{
    (void)base; (void)opaque;
    return js_strdup(context, strncmp(name, "./", 2) == 0 ? name + 2 : name);
}

static JSValue compile_value(JSContext *context, const replay_source *source)
{
    char *name = replay_allocate(source->name.length + 1);
    memcpy(name, source->name.data, source->name.length);
    char *code = replay_allocate(source->javascript.length + 1);
    memcpy(code, source->javascript.data, source->javascript.length);
    JSValue module = JS_Eval(context, code, source->javascript.length, name,
                             JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    free(code);
    free(name);
    return module;
}

static JSModuleDef *compile_module(JSContext *context, const replay_source *source)
{
    JSValue module = compile_value(context, source);
    if (JS_IsException(module)) return NULL;
    JSModuleDef *definition = JS_VALUE_GET_PTR(module);
    JS_FreeValue(context, module);
    return definition;
}

static JSModuleDef *load(JSContext *context, const char *name, void *opaque)
{
    const replay *data = opaque;
    if (strcmp(name, "tinyscript:host") == 0) {
        JSModuleDef *module = JS_NewCModule(context, name, host_module);
        if (module != NULL) JS_AddModuleExport(context, module, "request");
        return module;
    }
    for (size_t index = 0; index < data->source_count; ++index)
        if (bytes_equal(data->sources[index].name, bytes_of(name)))
            return compile_module(context, &data->sources[index]);
    JS_ThrowReferenceError(context, "no module %s in the replay data", name);
    return NULL;
}

static int interrupt(JSRuntime *runtime, void *opaque)
{
    (void)runtime;
    return ((const driver *)opaque)->aborted;
}

/* --- Running --- */

static char *exception_text(JSContext *context)
{
    JSValue exception = JS_GetException(context);
    const char *message = JS_ToCString(context, exception);
    text result = {0};
    text_string(&result, "uncaught exception: ");
    text_string(&result, message ? message : "(unprintable)");
    JS_FreeCString(context, message);
    JS_FreeValue(context, exception);
    return result.data;
}

static bool settle(JSContext *context, JSValue *completion)
{
    timers_settle(context);
    if (JS_IsException(*completion)) return false;
    if (JS_PromiseState(context, *completion) == JS_PROMISE_REJECTED) {
        JS_Throw(context, JS_PromiseResult(context, *completion));
        return false;
    }
    return true;
}

static int run(driver *state, JSContext *context)
{
    const replay *data = state->replay;
    JSValue module = compile_value(context, &data->sources[0]);
    if (JS_IsException(module)) {
        char *message = exception_text(context);
        fprintf(stderr, "%s\n", message);
        free(message);
        session_fail(&state->session, "the program did not compile");
        return 1;
    }
    JSModuleDef *entry = JS_VALUE_GET_PTR(module);
    JSValue completion = JS_EvalFunction(context, JS_DupValue(context, module));
    bool good = settle(context, &completion);
    JS_FreeValue(context, completion);
    value result = {.kind = VALUE_UNDEFINED};
    if (good && data->has_export) {
        JSValue namespace = JS_GetModuleNamespace(context, entry);
        JSAtom name = JS_NewAtomLen(context, (const char *)data->export_name.data, data->export_name.length);
        JSValue function = JS_GetProperty(context, namespace, name);
        JS_FreeAtom(context, name);
        JSValue returned = JS_IsFunction(context, function) ?
            JS_Call(context, function, JS_UNDEFINED, 0, NULL) : JS_UNDEFINED;
        good = !JS_IsException(returned);
        if (good) timers_settle(context);
        conversion converting = {context, &result, 0};
        if (good && !from_javascript(&converting, returned)) result = (value){.kind = VALUE_UNDEFINED};
        JS_FreeValue(context, returned);
        JS_FreeValue(context, function);
        JS_FreeValue(context, namespace);
    }
    JS_FreeValue(context, module);
    if (state->aborted) return 1;
    char *uncaught = good ? NULL : exception_text(context);
    ending end = {good ? 0 : 1, good ? &result : NULL, uncaught};
    int code = session_finish(&state->session, &end) ? 0 : 1;
    free(uncaught);
    return code;
}

int main(int count, char **arguments)
{
    replay data;
    if (count != 2 || !replay_load(arguments[1], &data)) {
        fprintf(stderr, "usage: replay-quickjs DATA.cbor (a transcript compiled by compile.xq)\n");
        return 2;
    }
    driver state = {.replay = &data};
    session_start(&state.session, &data);
    JSRuntime *runtime = JS_NewRuntime();
    JSContext *context = runtime == NULL ? NULL : JS_NewContext(runtime);
    if (context == NULL) return 2;
    JS_SetContextOpaque(context, &state);
    JS_SetModuleLoaderFunc(runtime, normalize, load, &data);
    JS_SetInterruptHandler(runtime, interrupt, &state);
    static const global_function globals[] = {
        {"console", "log", console_log}, {"console", "warn", console_log}, {"console", "error", console_log},
        {"Date", "now", clock_now}, {"Math", "random", random_next},
    };
    for (size_t index = 0; index < sizeof globals / sizeof globals[0]; ++index) install(context, &globals[index]);
    timers_install(context);
    encoding_install(context);
    int code = run(&state, context);
    JS_FreeContext(context);
    JS_FreeRuntime(runtime);
    return code;
}
