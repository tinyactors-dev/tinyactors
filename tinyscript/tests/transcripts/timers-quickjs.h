/* setTimeout and clearTimeout for the QuickJS-ng drivers, on the session's transcript clock
 * (session_timer_set, session_timer_next), so a program sees the same order and the same clock as
 * on Tinyscript, whose replay driver answers its timer.set requests from the same queue. A timer's
 * handler and arguments are held here until it fires or is cleared; an exception a handler throws
 * is dropped, as Tinyscript's timer job drops it. The drivers include it after quickjs.h and after
 * defining state_of(context), whose result has the session. */
#ifndef TINYSCRIPT_TIMERS_QUICKJS_H
#define TINYSCRIPT_TIMERS_QUICKJS_H

#include <stdlib.h>

typedef struct { uint64_t id; JSValue handler, arguments; } quickjs_timer;
static struct { quickjs_timer *items; size_t count, capacity; uint64_t next; } quickjs_timers;

static JSValue timer_set(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    if (count < 1 || !JS_IsFunction(context, arguments[0]))
        return JS_ThrowTypeError(context, "setTimeout requires a function");
    double delay = 0;
    if (count > 1 && !JS_IsUndefined(arguments[1]) && JS_ToFloat64(context, &delay, arguments[1]) < 0) return JS_EXCEPTION;
    if (quickjs_timers.count == quickjs_timers.capacity) {
        quickjs_timers.capacity = quickjs_timers.capacity ? quickjs_timers.capacity * 2 : 16;
        quickjs_timers.items = realloc(quickjs_timers.items, quickjs_timers.capacity * sizeof *quickjs_timers.items);
        if (quickjs_timers.items == NULL) return JS_ThrowOutOfMemory(context);
    }
    JSValue extra = JS_NewArray(context);
    for (int index = 2; index < count; ++index)
        JS_SetPropertyUint32(context, extra, (uint32_t)index - 2, JS_DupValue(context, arguments[index]));
    uint64_t id = ++quickjs_timers.next;
    quickjs_timers.items[quickjs_timers.count++] = (quickjs_timer){id, JS_DupValue(context, arguments[0]), extra};
    session_timer_set(&state_of(context)->session, id, delay != delay ? 0 : delay);
    return JS_NewFloat64(context, (double)id);
}

/* The timer with the id, taken out of the table (its values the caller's), or false. */
static bool timer_take(uint64_t id, quickjs_timer *taken)
{
    for (size_t index = 0; index < quickjs_timers.count; ++index)
        if (quickjs_timers.items[index].id == id) {
            *taken = quickjs_timers.items[index];
            quickjs_timers.items[index] = quickjs_timers.items[--quickjs_timers.count];
            return true;
        }
    return false;
}

static JSValue timer_clear(JSContext *context, JSValueConst self, int count, JSValueConst *arguments)
{
    (void)self;
    double id;
    quickjs_timer taken;
    if (count < 1 || !JS_IsNumber(arguments[0]) || JS_ToFloat64(context, &id, arguments[0]) < 0 || id < 1 ||
        !timer_take((uint64_t)id, &taken)) return JS_UNDEFINED;
    session_timer_cancel(&state_of(context)->session, taken.id);
    JS_FreeValue(context, taken.handler);
    JS_FreeValue(context, taken.arguments);
    return JS_UNDEFINED;
}

static void timers_install(JSContext *context)
{
    JSValue global = JS_GetGlobalObject(context);
    JS_SetPropertyStr(context, global, "setTimeout", JS_NewCFunction(context, timer_set, "setTimeout", 1));
    JS_SetPropertyStr(context, global, "clearTimeout", JS_NewCFunction(context, timer_clear, "clearTimeout", 0));
    JS_FreeValue(context, global);
}

/* The pending jobs, then each timer in turn, each followed by the jobs it queued. */
static void timers_settle(JSContext *context)
{
    JSContext *job_context;
    JSRuntime *runtime = JS_GetRuntime(context);
    for (;;) {
        while (JS_ExecutePendingJob(runtime, &job_context) > 0) {}
        uint64_t id;
        quickjs_timer timer;
        if (!session_timer_next(&state_of(context)->session, &id)) return;
        if (!timer_take(id, &timer)) continue;
        int64_t length = 0;
        JS_GetLength(context, timer.arguments, &length);
        JSValue *values = calloc((size_t)length + 1, sizeof *values);
        for (int64_t index = 0; index < length; ++index) values[index] = JS_GetPropertyUint32(context, timer.arguments, (uint32_t)index);
        JSValue returned = JS_Call(context, timer.handler, JS_UNDEFINED, (int)length, values);
        if (JS_IsException(returned)) JS_FreeValue(context, JS_GetException(context));
        JS_FreeValue(context, returned);
        for (int64_t index = 0; index < length; ++index) JS_FreeValue(context, values[index]);
        free(values);
        JS_FreeValue(context, timer.handler);
        JS_FreeValue(context, timer.arguments);
    }
}

#endif
