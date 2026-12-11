/* Native Node-API compiler wrapper for ta_tinyscript_compile. */
#include "addon.h"

#include <stdlib.h>
#include <string.h>

enum {
    TS_NAPI_INITIAL_COMPILE_WORKSPACE = 4u * 1024u * 1024u,
    TS_NAPI_MAX_COMPILE_WORKSPACE = 64u * 1024u * 1024u,
    TS_NAPI_INITIAL_IMAGE_BYTES = 256u * 1024u,
    TS_NAPI_MAX_IMAGE_BYTES = 16u * 1024u * 1024u
};

typedef struct {
    ta_tinyscript_source *entries;
    uint32_t count;
} ts_napi_sources;

typedef struct {
    ta_tinyscript_script *entries;
    uint32_t count;
} ts_napi_scripts;

static napi_status ts_napi_read_sources(napi_env env, napi_value array, ts_napi_sources *out) {
    *out = (ts_napi_sources){NULL, 0u};
    napi_valuetype type = napi_undefined;
    napi_status status = napi_typeof(env, array, &type);
    if (status != napi_ok || type == napi_undefined || type == napi_null) return status;
    uint32_t length = 0u;
    status = napi_get_array_length(env, array, &length);
    if (status != napi_ok || length == 0u) return status;
    ta_tinyscript_source *entries = (ta_tinyscript_source *)calloc(length, sizeof *entries);
    if (entries == NULL) {
        napi_throw_error(env, NULL, "out of memory reading source list");
        return napi_pending_exception;
    }
    for (uint32_t index = 0u; index < length; ++index) {
        napi_value element = NULL;
        ts_napi_field name_field = {"name", NULL};
        ts_napi_field text_field = {"text", NULL};
        status = napi_get_element(env, array, index, &element);
        if (status == napi_ok) status = ts_napi_get_named(env, element, &name_field);
        if (status == napi_ok) status = ts_napi_get_named(env, element, &text_field);
        if (status == napi_ok) status = ts_napi_read_uint8array(env, name_field.value, &entries[index].name);
        if (status == napi_ok) status = ts_napi_read_uint8array(env, text_field.value, &entries[index].text);
        if (status != napi_ok) {
            free(entries);
            return status;
        }
    }
    out->entries = entries;
    out->count = length;
    return napi_ok;
}

static napi_status ts_napi_read_scripts(napi_env env, napi_value array, ts_napi_scripts *out) {
    *out = (ts_napi_scripts){NULL, 0u};
    napi_valuetype type = napi_undefined;
    napi_status status = napi_typeof(env, array, &type);
    if (status != napi_ok || type == napi_undefined || type == napi_null) return status;
    uint32_t length = 0u;
    status = napi_get_array_length(env, array, &length);
    if (status != napi_ok || length == 0u) return status;
    ta_tinyscript_script *entries = (ta_tinyscript_script *)calloc(length, sizeof *entries);
    if (entries == NULL) {
        napi_throw_error(env, NULL, "out of memory reading script list");
        return napi_pending_exception;
    }
    for (uint32_t index = 0u; index < length; ++index) {
        napi_value element = NULL;
        ts_napi_field export_field = {"exportName", NULL};
        ts_napi_field declare_field = {"declareName", NULL};
        status = napi_get_element(env, array, index, &element);
        if (status == napi_ok) {
            status = ts_napi_read_u32_prop(env, (ts_napi_field){"source", element}, &entries[index].source);
        }
        if (status == napi_ok) status = ts_napi_get_named(env, element, &export_field);
        if (status == napi_ok) status = ts_napi_read_uint8array(env, export_field.value, &entries[index].export_name);
        if (status == napi_ok) status = ts_napi_get_named(env, element, &declare_field);
        if (status == napi_ok) {
            napi_valuetype declare_type = napi_undefined;
            status = napi_typeof(env, declare_field.value, &declare_type);
            if (status == napi_ok && declare_type != napi_undefined && declare_type != napi_null) {
                status = ts_napi_read_uint8array(env, declare_field.value, &entries[index].declare_name);
            }
        }
        if (status != napi_ok) {
            free(entries);
            return status;
        }
    }
    out->entries = entries;
    out->count = length;
    return napi_ok;
}

static napi_value ts_napi_compile(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "compile requires a request object");
        return NULL;
    }

    ts_napi_field sources_field = {"sources", NULL};
    ts_napi_field files_field = {"files", NULL};
    ts_napi_field scripts_field = {"scripts", NULL};
    uint32_t entry_source = 0u, target = TA_TINYSCRIPT_TARGET_BYTECODE, debug = 1u;
    if (ts_napi_get_named(env, args[0], &sources_field) != napi_ok ||
        ts_napi_get_named(env, args[0], &files_field) != napi_ok ||
        ts_napi_get_named(env, args[0], &scripts_field) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"entrySource", args[0]}, &entry_source) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"target", args[0]}, &target) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"debug", args[0]}, &debug) != napi_ok) {
        return NULL;
    }

    ts_napi_sources sources = {0};
    ts_napi_sources files = {0};
    ts_napi_scripts scripts = {0};
    if (ts_napi_read_sources(env, sources_field.value, &sources) != napi_ok ||
        ts_napi_read_sources(env, files_field.value, &files) != napi_ok ||
        ts_napi_read_scripts(env, scripts_field.value, &scripts) != napi_ok) {
        free(sources.entries);
        free(files.entries);
        free(scripts.entries);
        return NULL;
    }

    if (sources.count == 0u || entry_source >= sources.count) {
        free(sources.entries);
        free(files.entries);
        free(scripts.entries);
        ta_tinyscript_diagnostic diag = {"no source staged for compilation", 0u, 0u, {NULL, 0u}};
        napi_value err = NULL;
        ts_napi_error_info err_info = {TA_TINYSCRIPT_INVALID, &diag};
        return ts_napi_make_error_result(env, &err_info, &err) == napi_ok ? err : NULL;
    }

    size_t workspace_size = TS_NAPI_INITIAL_COMPILE_WORKSPACE;
    size_t image_size = TS_NAPI_INITIAL_IMAGE_BYTES;
    uint8_t *workspace = NULL;
    uint8_t *image = NULL;
    ta_tinyscript_compile_result result = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;

    for (;;) {
        workspace = (uint8_t *)malloc(workspace_size);
        image = (uint8_t *)malloc(image_size);
        if (workspace == NULL || image == NULL) {
            free(workspace);
            free(image);
            workspace = NULL;
            image = NULL;
            status = TA_TINYSCRIPT_LIMIT;
            result.diagnostic = (ta_tinyscript_diagnostic){"out of native memory", 0u, 0u, {NULL, 0u}};
            break;
        }
        ta_tinyscript_compile_request request = {
            .sources = sources.entries,
            .source_count = sources.count,
            .entry_source = entry_source,
            .debug = debug != 0u ? 1u : 0u,
            .workspace = {workspace, workspace_size, 0u},
            .files = files.count > 0u ? files.entries : NULL,
            .file_count = files.count,
            .scripts = scripts.count > 0u ? scripts.entries : NULL,
            .script_count = scripts.count,
            .target = target,
        };
        result = (ta_tinyscript_compile_result){.image = {image, image_size, 0u}};
        status = ta_tinyscript_compile(&request, &result);
        if (status != TA_TINYSCRIPT_LIMIT) break;
        const char *message = result.diagnostic.message;
        bool need_image = message != NULL && strstr(message, "output buffer") != NULL;
        bool need_workspace = message != NULL && strstr(message, "workspace") != NULL;
        if (!need_image && !need_workspace) break;
        if (need_image && image_size < TS_NAPI_MAX_IMAGE_BYTES) {
            free(workspace);
            free(image);
            image_size *= 2u;
            continue;
        }
        if (need_workspace && workspace_size < TS_NAPI_MAX_COMPILE_WORKSPACE) {
            free(workspace);
            free(image);
            workspace_size *= 2u;
            continue;
        }
        break;
    }

    napi_value out = NULL;
    napi_status js_status = napi_ok;
    if (status == TA_TINYSCRIPT_OK) {
        napi_value ok = NULL, image_val = NULL;
        js_status = napi_create_object(env, &out);
        if (js_status == napi_ok) js_status = napi_get_boolean(env, true, &ok);
        if (js_status == napi_ok) {
            js_status = ts_napi_make_uint8array(env, (ta_tinyscript_bytes){image, result.image.length}, &image_val);
        }
        if (js_status == napi_ok) {
            const ts_napi_field fields[] = {{"ok", ok}, {"image", image_val}, {NULL, NULL}};
            js_status = ts_napi_set_fields(env, out, fields);
        }
    } else {
        /* Read diagnostic strings before freeing workspace (diagnostic.name borrows workspace). */
        ts_napi_error_info err_info = {status, &result.diagnostic};
        js_status = ts_napi_make_error_result(env, &err_info, &out);
    }

    free(workspace);
    free(image);
    free(sources.entries);
    free(files.entries);
    free(scripts.entries);
    return js_status == napi_ok ? out : NULL;
}

napi_status ts_napi_compile_define(napi_env env, napi_value exports) {
    const napi_property_descriptor properties[] = {
        {"compile", NULL, ts_napi_compile, NULL, NULL, NULL, napi_enumerable, NULL},
    };
    return napi_define_properties(env, exports, sizeof properties / sizeof properties[0], properties);
}
