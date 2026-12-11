/* Native Node-API wrappers for ta_tinyscript_program. */
#include "addon.h"

#include <stdlib.h>

static const napi_type_tag ts_napi_program_tag = {0x6b2f94c1d8314b72ull, 0x9c4e71a2f0583d19ull};

static void ts_napi_program_close_inner(ts_napi_program *wrapper) {
    if (wrapper->closed) return;
    if (wrapper->program != NULL) {
        ta_tinyscript_program_close(wrapper->program);
        wrapper->program = NULL;
    }
    if (wrapper->image != NULL) {
        size_t alloc_size = wrapper->image_length > 0u ? wrapper->image_length : 1u;
        ts_napi_free_tracked(wrapper->env, wrapper->image, alloc_size);
        wrapper->image = NULL;
    }
    wrapper->closed = 1u;
}

static void ts_napi_program_maybe_free(ts_napi_program *wrapper) {
    if (wrapper->open_sessions > 0u) return;
    if (wrapper->finalized) {
        ts_napi_program_close_inner(wrapper);
        free(wrapper);
    }
}

void ts_napi_program_retain(ts_napi_program *program) {
    program->open_sessions += 1u;
}

void ts_napi_program_release(ts_napi_program *program) {
    if (program == NULL || program->open_sessions == 0u) return;
    program->open_sessions -= 1u;
    ts_napi_program_maybe_free(program);
}

static void ts_napi_program_finalize(napi_env env, void *data, void *hint) {
    (void)env;
    (void)hint;
    ts_napi_program *wrapper = (ts_napi_program *)data;
    if (wrapper == NULL) return;
    wrapper->finalized = 1u;
    ts_napi_program_maybe_free(wrapper);
}

ts_napi_program *ts_napi_program_unwrap(napi_env env, napi_value value) {
    bool matched = false;
    if (napi_check_object_type_tag(env, value, &ts_napi_program_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Program handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, value, &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Program handle");
        return NULL;
    }
    ts_napi_program *wrapper = (ts_napi_program *)data;
    if (wrapper->closed || wrapper->program == NULL) {
        napi_throw_type_error(env, NULL, "program is closed");
        return NULL;
    }
    return wrapper;
}

static napi_value ts_napi_program_open(napi_env env, napi_callback_info info) {
    ts_napi_instance *instance = ts_napi_instance_of(env);
    if (instance == NULL) return NULL;
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "programOpen requires image bytes");
        return NULL;
    }
    ta_tinyscript_bytes image = {NULL, 0u};
    if (ts_napi_read_uint8array(env, args[0], &image) != napi_ok) return NULL;
    if (image.length == 0u) {
        ta_tinyscript_diagnostic diag = {"image bytes missing or empty", 0u, 0u, {NULL, 0u}};
        napi_value err = NULL;
        ts_napi_error_info err_info = {TA_TINYSCRIPT_INVALID, &diag};
        return ts_napi_make_error_result(env, &err_info, &err) == napi_ok ? err : NULL;
    }

    ts_napi_program *wrapper = (ts_napi_program *)calloc(1u, sizeof *wrapper);
    if (wrapper == NULL) {
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }
    uint8_t *image_copy = ts_napi_dup_bytes(env, image);
    if (image_copy == NULL) {
        free(wrapper);
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }
    ta_tinyscript_program_request request = {
        .image = {image_copy, image.length},
        .allocator = instance->allocator,
    };
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_program_open(&request, &program, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        napi_value err = NULL;
        ts_napi_error_info err_info = {status, &diagnostic};
        napi_status js_status = ts_napi_make_error_result(env, &err_info, &err);
        ts_napi_free_tracked(env, image_copy, image.length);
        free(wrapper);
        return js_status == napi_ok ? err : NULL;
    }

    wrapper->env = env;
    wrapper->program = program;
    wrapper->image = image_copy;
    wrapper->image_length = image.length;

    napi_value handle = NULL, result = NULL, ok = NULL;
    if (napi_create_object(env, &handle) != napi_ok ||
        napi_type_tag_object(env, handle, &ts_napi_program_tag) != napi_ok ||
        napi_wrap(env, handle, wrapper, ts_napi_program_finalize, NULL, NULL) != napi_ok) {
        ts_napi_program_close_inner(wrapper);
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

static napi_value ts_napi_program_close(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "programClose requires a handle");
        return NULL;
    }
    bool matched = false;
    if (napi_check_object_type_tag(env, args[0], &ts_napi_program_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Program handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, args[0], &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Program handle");
        return NULL;
    }
    ts_napi_program *wrapper = (ts_napi_program *)data;
    ta_tinyscript_status result_status = TA_TINYSCRIPT_OK;
    if (!wrapper->closed) {
        if (wrapper->open_sessions > 0u) {
            result_status = TA_TINYSCRIPT_INVALID;
        } else {
            ts_napi_program_close_inner(wrapper);
        }
    }
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)result_status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_program_disassemble(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "programDisassemble requires a handle");
        return NULL;
    }
    ts_napi_program *wrapper = ts_napi_program_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    ts_napi_buffer out = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    if (ts_napi_buffer_reserve(&out, TS_NAPI_INITIAL_BUFFER_BYTES)) {
        ta_tinyscript_buffer target = {out.data, out.capacity, 0u};
        status = ta_tinyscript_disassemble(wrapper->program, &target);
        if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
            if (ts_napi_buffer_reserve(&out, target.length)) {
                target = (ta_tinyscript_buffer){out.data, out.capacity, 0u};
                status = ta_tinyscript_disassemble(wrapper->program, &target);
            }
        }
        if (status == TA_TINYSCRIPT_OK) out.length = target.length;
    }

    napi_value result = NULL, status_val = NULL, text_val = NULL;
    napi_status js_status = napi_create_object(env, &result);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok) {
        if (status == TA_TINYSCRIPT_OK) {
            js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){out.data, out.length}, &text_val);
        } else {
            js_status = napi_get_null(env, &text_val);
        }
    }
    ts_napi_buffer_free(&out);
    if (js_status == napi_ok) {
        const ts_napi_field fields[] = {{"status", status_val}, {"text", text_val}, {NULL, NULL}};
        js_status = ts_napi_set_fields(env, result, fields);
    }
    return js_status == napi_ok ? result : NULL;
}

napi_status ts_napi_program_define(napi_env env, napi_value exports) {
    const napi_property_descriptor properties[] = {
        {"programOpen", NULL, ts_napi_program_open, NULL, NULL, NULL, napi_enumerable, NULL},
        {"programClose", NULL, ts_napi_program_close, NULL, NULL, NULL, napi_enumerable, NULL},
        {"programDisassemble", NULL, ts_napi_program_disassemble, NULL, NULL, NULL, napi_enumerable, NULL},
    };
    return napi_define_properties(env, exports, sizeof properties / sizeof properties[0], properties);
}
