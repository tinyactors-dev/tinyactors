/* Record a corpus program's run on the vendored QuickJS-ng.
 *
 *   record-quickjs DRAFT.cbor > RECORDING.json
 *
 * A copy of tests/replay-quickjs.c (the same engine set-up, globals, module
 * loader and value conversions) that records instead of checking. The
 * draft is a transcript compiled by tests/transcripts/compile.xq whose
 * requests carry canned replies: each host request the program makes takes
 * the next request of the draft whose method matches, whatever the draft's
 * arguments are, and the arguments the program passed are recorded. Its
 * advances move the clock as the replay does. The recording is JSON:
 *   {"steps": [{"request": method, "arguments": [values], "throws": bool,
 *               "reply": value} | {"advance": ms}, ...],
 *    "stdout": text, "exit": 0 | 1, "result": value (when the export
 *    returned one), "uncaught": text (when it threw), "unanswered": method
 *    (when the draft had no reply for a request)}
 * with each value tagged by its kind: {"string": s}, {"number": "1.5"},
 * {"bigint": "12"}, {"boolean": true}, {"null": true}, {"undefined": true},
 * {"bytes": "00ff"}, {"array": [values]}, {"map": [[key, value], ...]}.
 * corpus/tools/record.xq turns it into the transcript. Exit status: 0 when
 * it recorded, 2 when the draft could not be read. */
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
    replay_bytes unanswered;
    text steps; /* The recorded steps, JSON items separated by commas. */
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

/* --- The recording, as JSON --- */

static void json_string(text *output, replay_bytes string)
{
    text_string(output, "\"");
    for (size_t index = 0; index < string.length; ++index) {
        uint8_t byte = string.data[index];
        char escape[8];
        if (byte == '"' || byte == '\\') { escape[0] = '\\'; escape[1] = (char)byte; text_append(output, escape, 2); }
        else if (byte < 0x20) { snprintf(escape, sizeof escape, "\\u%04x", byte); text_string(output, escape); }
        else text_append(output, (const char *)&byte, 1);
    }
    text_string(output, "\"");
}

static void json_number(text *output, double number)
{
    char digits[40];
    if (number != number) snprintf(digits, sizeof digits, "NaN");
    else if (number == 1.0 / 0.0) snprintf(digits, sizeof digits, "INF");
    else if (number == -1.0 / 0.0) snprintf(digits, sizeof digits, "-INF");
    else snprintf(digits, sizeof digits, "%.17g", number);
    text_string(output, "\"");
    text_string(output, digits);
    text_string(output, "\"");
}

static void json_value(text *output, const value *input)
{
    switch (input->kind) {
    case VALUE_UNDEFINED: text_string(output, "{\"undefined\": true}"); break;
    case VALUE_NULL: text_string(output, "{\"null\": true}"); break;
    case VALUE_FALSE: text_string(output, "{\"boolean\": false}"); break;
    case VALUE_TRUE: text_string(output, "{\"boolean\": true}"); break;
    case VALUE_NUMBER: text_string(output, "{\"number\": "); json_number(output, input->number); text_string(output, "}"); break;
    case VALUE_BIGINT: {
        text digits = {0};
        bigint_decimal(&digits, input);
        text_string(output, "{\"bigint\": ");
        json_string(output, (replay_bytes){(const uint8_t *)digits.data, digits.length});
        text_string(output, "}");
        free(digits.data);
        break;
    }
    case VALUE_STRING: text_string(output, "{\"string\": "); json_string(output, input->bytes); text_string(output, "}"); break;
    case VALUE_BYTES:
        text_string(output, "{\"bytes\": \"");
        for (size_t index = 0; index < input->bytes.length; ++index) {
            char hex[3];
            snprintf(hex, sizeof hex, "%02x", input->bytes.data[index]);
            text_append(output, hex, 2);
        }
        text_string(output, "\"}");
        break;
    case VALUE_ARRAY:
        text_string(output, "{\"array\": [");
        for (size_t index = 0; index < input->count; ++index) {
            if (index) text_string(output, ", ");
            json_value(output, &input->items[index]);
        }
        text_string(output, "]}");
        break;
    case VALUE_MAP:
        text_string(output, "{\"map\": [");
        for (size_t index = 0; index < input->count; ++index) {
            if (index) text_string(output, ", ");
            text_string(output, "[");
            json_string(output, input->items[2 * index].bytes);
            text_string(output, ", ");
            json_value(output, &input->items[2 * index + 1]);
            text_string(output, "]");
        }
        text_string(output, "]}");
        break;
    }
}

static void record_separator(driver *state)
{
    if (state->steps.length) text_string(&state->steps, ", ");
}

static void record_advance(driver *state, double milliseconds)
{
    record_separator(state);
    text_string(&state->steps, "{\"advance\": ");
    json_number(&state->steps, milliseconds);
    text_string(&state->steps, "}");
}

typedef struct { replay_bytes method; const value *arguments; const step *answer; } recorded_request;

static void record_request(driver *state, const recorded_request *request)
{
    record_separator(state);
    text_string(&state->steps, "{\"request\": ");
    json_string(&state->steps, request->method);
    text_string(&state->steps, ", \"arguments\": [");
    for (size_t index = 0; index < request->arguments->count; ++index) {
        if (index) text_string(&state->steps, ", ");
        json_value(&state->steps, &request->arguments->items[index]);
    }
    text_string(&state->steps, request->answer->throws ? "], \"throws\": true, \"reply\": " :
                                                         "], \"throws\": false, \"reply\": ");
    json_value(&state->steps, &request->answer->reply);
    text_string(&state->steps, "}");
}

/* --- The host: canned replies taken in order, the calls recorded --- */

/* The draft's advances from here to its next request: applied to the clock
 * and recorded, as the replay applies them after the request before. */
static void take_advances(driver *state)
{
    const replay *data = state->replay;
    while (state->session.step < data->step_count && data->steps[state->session.step].kind == STEP_ADVANCE) {
        const step *advance = &data->steps[state->session.step++];
        state->session.now += advance->milliseconds;
        record_advance(state, advance->milliseconds);
    }
}

/* The draft's next request, or NULL when none is left or its method differs
 * from the call's. */
static const step *next_reply(driver *state, replay_bytes method)
{
    const replay *data = state->replay;
    if (state->session.step >= data->step_count) return NULL;
    const step *candidate = &data->steps[state->session.step];
    if (!bytes_equal(candidate->method, method)) return NULL;
    ++state->session.step;
    return candidate;
}

static JSValue host_request(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    driver *state = state_of(context);
    if (count < 2 || !JS_IsString(arguments[0]) || !JS_IsArray(arguments[1]))
        return JS_ThrowTypeError(context, "Host request requires a method name and an argument array");
    value *call_arguments = replay_allocate(sizeof(value));
    conversion converting = {context, call_arguments, 0};
    if (!from_javascript(&converting, arguments[1]) || call_arguments->kind != VALUE_ARRAY)
        return JS_ThrowTypeError(context, "Host request contains a value outside the CBOR data model");
    replay_bytes method = copy_string(context, arguments[0]);
    const step *answer = next_reply(state, method);
    if (answer == NULL) {
        state->aborted = true;
        state->unanswered = method;
        JS_ThrowInternalError(context, "the draft has no reply for this request");
        JSValue exception = JS_GetException(context);
        JS_SetUncatchableError(context, exception);
        return JS_Throw(context, exception);
    }
    record_request(state, &(recorded_request){method, call_arguments, answer});
    take_advances(state);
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
    if (JS_IsObject(exception)) { /* The stack too, for the recording only: where it was thrown. */
        JSValue stack = JS_GetPropertyStr(context, exception, "stack");
        const char *where = JS_IsString(stack) ? JS_ToCString(context, stack) : NULL;
        if (where != NULL) { text_string(&result, "\n"); text_string(&result, where); JS_FreeCString(context, where); }
        JS_FreeValue(context, stack);
    }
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

typedef struct { int exit; const value *result; const char *uncaught; } recorded_end;

static void write_recording(driver *state, const recorded_end *end)
{
        text output = {0};
    text_string(&output, "{\"steps\": [");
    if (state->steps.length) text_append(&output, state->steps.data, state->steps.length);
    text_string(&output, "],\n \"stdout\": ");
    json_string(&output, (replay_bytes){(const uint8_t *)state->session.output.data, state->session.output.length});
    char exit_text[32];
    snprintf(exit_text, sizeof exit_text, ",\n \"exit\": %d", end->exit);
    text_string(&output, exit_text);
    if (end->result != NULL) {
        text_string(&output, ",\n \"result\": ");
        json_value(&output, end->result);
    }
    if (end->uncaught != NULL) {
        text_string(&output, ",\n \"uncaught\": ");
        json_string(&output, bytes_of(end->uncaught));
    }
    if (state->unanswered.data != NULL) {
        text_string(&output, ",\n \"unanswered\": ");
        json_string(&output, state->unanswered);
    }
    text_string(&output, "}\n");
    fwrite(output.data, 1, output.length, stdout);
    free(output.data);
}

static int run(driver *state, JSContext *context)
{
    const replay *data = state->replay;
    JSValue module = compile_value(context, &data->sources[0]);
    if (JS_IsException(module)) {
        char *message = exception_text(context);
        write_recording(state, &(recorded_end){1, NULL, message});
        free(message);
        return 0;
    }
    JSModuleDef *entry = JS_VALUE_GET_PTR(module);
    JSValue completion = JS_EvalFunction(context, JS_DupValue(context, module));
    bool good = settle(context, &completion);
    JS_FreeValue(context, completion);
    value result = {.kind = VALUE_UNDEFINED};
    bool has_result = false;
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
        has_result = good && !JS_IsUndefined(returned) && from_javascript(&converting, returned);
        JS_FreeValue(context, returned);
        JS_FreeValue(context, function);
        JS_FreeValue(context, namespace);
    }
    JS_FreeValue(context, module);
    char *uncaught = good ? NULL : exception_text(context);
    write_recording(state, &(recorded_end){good && !state->aborted ? 0 : 1, has_result ? &result : NULL, uncaught});
    free(uncaught);
    return 0;
}

int main(int count, char **arguments)
{
    replay data;
    if (count != 2 || !replay_load(arguments[1], &data)) {
        fprintf(stderr, "usage: record-quickjs DRAFT.cbor (a draft transcript compiled by compile.xq)\n");
        return 2;
    }
    driver state = {.replay = &data};
    session_start(&state.session, &data);
    state.session.step = 0; /* Advances are taken as requests come, to record them in place. */
    state.session.now = data.clock;
    take_advances(&state);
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
