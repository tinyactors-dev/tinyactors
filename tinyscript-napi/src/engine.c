/* Native Node-API wrappers for ta_tinyscript_engine. */
#include "addon.h"

#include <stdlib.h>

static const napi_type_tag ts_napi_engine_tag = {0x3d8a21e7b5409f13ull, 0xa219c6f480e75b4bull};

static ta_tinyscript_status ts_napi_engine_close_inner(ts_napi_engine *wrapper) {
    if (wrapper->closed) return TA_TINYSCRIPT_OK;
    if (wrapper->engine != NULL) {
        ta_tinyscript_status status = ta_tinyscript_engine_close(wrapper->engine);
        if (status != TA_TINYSCRIPT_OK) return status;
        wrapper->engine = NULL;
    }
    if (wrapper->workspace != NULL) {
        ts_napi_free_tracked(wrapper->env, wrapper->workspace, wrapper->workspace_length);
        wrapper->workspace = NULL;
    }
    wrapper->closed = 1u;
    return TA_TINYSCRIPT_OK;
}

static void ts_napi_engine_maybe_free(ts_napi_engine *wrapper) {
    if (wrapper->open_sessions > 0u) return;
    if (wrapper->finalized) {
        ts_napi_engine_close_inner(wrapper);
        free(wrapper);
    }
}

void ts_napi_engine_retain(ts_napi_engine *engine) {
    engine->open_sessions += 1u;
}

void ts_napi_engine_release(ts_napi_engine *engine) {
    if (engine == NULL || engine->open_sessions == 0u) return;
    engine->open_sessions -= 1u;
    ts_napi_engine_maybe_free(engine);
}

static void ts_napi_engine_finalize(napi_env env, void *data, void *hint) {
    (void)env;
    (void)hint;
    ts_napi_engine *wrapper = (ts_napi_engine *)data;
    if (wrapper == NULL) return;
    wrapper->finalized = 1u;
    ts_napi_engine_maybe_free(wrapper);
}

ts_napi_engine *ts_napi_engine_unwrap(napi_env env, napi_value value) {
    bool matched = false;
    if (napi_check_object_type_tag(env, value, &ts_napi_engine_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Engine handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, value, &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Engine handle");
        return NULL;
    }
    ts_napi_engine *wrapper = (ts_napi_engine *)data;
    if (wrapper->closed || wrapper->engine == NULL) {
        napi_throw_type_error(env, NULL, "engine is closed");
        return NULL;
    }
    return wrapper;
}

static napi_value ts_napi_engine_open(napi_env env, napi_callback_info info) {
    ts_napi_instance *instance = ts_napi_instance_of(env);
    if (instance == NULL) return NULL;
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "engineOpen requires an options object");
        return NULL;
    }

    uint32_t workspace_bytes = 0u, compile_cache_bytes = 0u, max_call_depth = 0u;
    uint32_t host_packet_bytes = 0u, host_scratch_bytes = 0u, host_hooks = 0u;
    if (ts_napi_read_u32_prop(env, (ts_napi_field){"workspaceBytes", args[0]}, &workspace_bytes) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"compileCacheBytes", args[0]}, &compile_cache_bytes) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"maxCallDepth", args[0]}, &max_call_depth) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"hostPacketBytes", args[0]}, &host_packet_bytes) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"hostScratchBytes", args[0]}, &host_scratch_bytes) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"hostHooks", args[0]}, &host_hooks) != napi_ok) {
        return NULL;
    }

    if (workspace_bytes == 0u) workspace_bytes = TS_NAPI_DEFAULT_ENGINE_WORKSPACE;
    if (workspace_bytes < TS_NAPI_MIN_ENGINE_WORKSPACE) workspace_bytes = TS_NAPI_MIN_ENGINE_WORKSPACE;
    if (host_packet_bytes == 0u) host_packet_bytes = TS_NAPI_DEFAULT_HOST_PACKET;
    if (host_scratch_bytes == 0u) host_scratch_bytes = TS_NAPI_DEFAULT_HOST_SCRATCH;

    ts_napi_engine *wrapper = (ts_napi_engine *)calloc(1u, sizeof *wrapper);
    if (wrapper == NULL) {
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }
    uint8_t *workspace = (uint8_t *)ts_napi_alloc_tracked(env, workspace_bytes);
    if (workspace == NULL) {
        free(wrapper);
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }

    ta_tinyscript_engine_request request = {
        .workspace = {workspace, workspace_bytes, 0u},
        .allocator = instance->allocator,
        .compile_cache_bytes = compile_cache_bytes,
        .max_call_depth = max_call_depth,
        .host_packet = {NULL, host_packet_bytes, 0u},
        .host_scratch = {NULL, host_scratch_bytes, 0u},
        .host_hooks = host_hooks,
    };
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_status status = ta_tinyscript_engine_open(&request, &engine);
    if (status != TA_TINYSCRIPT_OK) {
        ts_napi_free_tracked(env, workspace, workspace_bytes);
        free(wrapper);
        napi_value err = NULL;
        return ts_napi_make_status_result(env, status, &err) == napi_ok ? err : NULL;
    }

    wrapper->env = env;
    wrapper->engine = engine;
    wrapper->workspace = workspace;
    wrapper->workspace_length = workspace_bytes;

    napi_value handle = NULL, result = NULL, ok = NULL;
    if (napi_create_object(env, &handle) != napi_ok ||
        napi_type_tag_object(env, handle, &ts_napi_engine_tag) != napi_ok ||
        napi_wrap(env, handle, wrapper, ts_napi_engine_finalize, NULL, NULL) != napi_ok) {
        ts_napi_engine_close_inner(wrapper);
        free(wrapper);
        return NULL;
    }
    if (napi_create_object(env, &result) != napi_ok ||
        napi_get_boolean(env, true, &ok) != napi_ok) {
        return NULL;
    }
    const ts_napi_field fields[] = {{"ok", ok}, {"handle", handle}, {NULL, NULL}};
    return ts_napi_set_fields(env, result, fields) == napi_ok ? result : NULL;
}

static napi_value ts_napi_engine_close(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "engineClose requires a handle");
        return NULL;
    }
    bool matched = false;
    if (napi_check_object_type_tag(env, args[0], &ts_napi_engine_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Engine handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, args[0], &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Engine handle");
        return NULL;
    }
    ts_napi_engine *wrapper = (ts_napi_engine *)data;
    ta_tinyscript_status result_status = TA_TINYSCRIPT_OK;
    if (!wrapper->closed) {
        if (wrapper->open_sessions > 0u) {
            result_status = TA_TINYSCRIPT_INVALID;
        } else {
            result_status = ts_napi_engine_close_inner(wrapper);
        }
    }
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)result_status, &out) == napi_ok ? out : NULL;
}

napi_status ts_napi_engine_define(napi_env env, napi_value exports) {
    const napi_property_descriptor properties[] = {
        {"engineOpen", NULL, ts_napi_engine_open, NULL, NULL, NULL, napi_enumerable, NULL},
        {"engineClose", NULL, ts_napi_engine_close, NULL, NULL, NULL, napi_enumerable, NULL},
    };
    return napi_define_properties(env, exports, sizeof properties / sizeof properties[0], properties);
}
