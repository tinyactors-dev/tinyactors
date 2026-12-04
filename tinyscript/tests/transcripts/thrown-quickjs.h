/* A transcript's thrown reply as QuickJS-ng throws it, the same error Tinyscript makes of a
 * [2, id, error] reply (d-thrown-reply): a map becomes an instance of the built-in error class its
 * name names, else an Error keeping that name; a string message is the error's own message, as the
 * constructor makes it, and the map's other fields are its own. Anything else is thrown as it is.
 * The QuickJS-ng drivers include it after quickjs.h. */
#ifndef TINYSCRIPT_THROWN_QUICKJS_H
#define TINYSCRIPT_THROWN_QUICKJS_H

#include <string.h>

static const char *const thrown_classes[] = {
    "Error", "EvalError", "RangeError", "ReferenceError", "SyntaxError", "TypeError", "URIError",
    "AggregateError", "SuppressedError",
};

/* The built-in error class name names, or NULL. */
static const char *thrown_class(JSContext *context, JSValueConst name)
{
    if (!JS_IsString(name)) return NULL;
    const char *text = JS_ToCString(context, name);
    const char *found = NULL;
    for (size_t index = 0; text != NULL && index < sizeof thrown_classes / sizeof *thrown_classes; ++index)
        if (strcmp(text, thrown_classes[index]) == 0) found = thrown_classes[index];
    JS_FreeCString(context, text);
    return found;
}

/* Takes data and throws the error made of it. */
static JSValue throw_reply(JSContext *context, JSValue data)
{
    if (!JS_IsObject(data) || JS_IsArray(data)) return JS_Throw(context, data);
    JSValue name = JS_GetPropertyStr(context, data, "name");
    const char *class_name = thrown_class(context, name);
    JS_FreeValue(context, name);
    JSValue global = JS_GetGlobalObject(context);
    JSValue constructor = JS_GetPropertyStr(context, global, class_name != NULL ? class_name : "Error");
    JS_FreeValue(context, global);
    /* AggregateError takes its errors first; neither it nor SuppressedError keeps them here. */
    JSValue errors = JS_NewArray(context);
    bool aggregate = class_name != NULL && strcmp(class_name, "AggregateError") == 0;
    JSValue error = JS_CallConstructor(context, constructor, aggregate ? 1 : 0, &errors);
    JS_FreeValue(context, errors);
    JS_FreeValue(context, constructor);
    if (JS_IsException(error)) {
        JS_FreeValue(context, data);
        return error;
    }
    for (size_t index = 0; index < 3; ++index) {
        static const char *const made[] = {"errors", "error", "suppressed"};
        JSAtom atom = JS_NewAtom(context, made[index]);
        JS_DeleteProperty(context, error, atom, 0);
        JS_FreeAtom(context, atom);
    }
    JSPropertyEnum *fields;
    uint32_t count;
    if (JS_GetOwnPropertyNames(context, &fields, &count, data, JS_GPN_STRING_MASK | JS_GPN_ENUM_ONLY) < 0) {
        JS_FreeValue(context, error);
        JS_FreeValue(context, data);
        return JS_EXCEPTION;
    }
    for (uint32_t index = 0; index < count; ++index) {
        const char *key = JS_AtomToCString(context, fields[index].atom);
        bool is_message = key != NULL && strcmp(key, "message") == 0;
        bool is_name = key != NULL && strcmp(key, "name") == 0;
        JS_FreeCString(context, key);
        if (is_name && class_name != NULL) continue;
        JSValue field = JS_GetProperty(context, data, fields[index].atom);
        if (is_message && !JS_IsString(field)) JS_FreeValue(context, field);
        else JS_DefinePropertyValue(context, error, fields[index].atom, field,
                                    is_message ? JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE : JS_PROP_C_W_E);
    }
    JS_FreePropertyEnum(context, fields, count);
    JS_FreeValue(context, data);
    return JS_Throw(context, error);
}

#endif
