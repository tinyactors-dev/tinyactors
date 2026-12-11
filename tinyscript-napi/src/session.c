/* Native Node-API wrappers for ta_tinyscript_session, execution, host protocol,
 * offload/reload, generators, jobs, GC, and reading results. */
#include "addon.h"

#include <stdlib.h>

static const napi_type_tag ts_napi_session_tag = {0x7c14a9b205f3e861ull, 0x4e8210d9c7a6b352ull};

static void ts_napi_session_free_owned(napi_env env, ts_napi_session_owned *owned) {
    if (owned->input.data != NULL) {
        size_t alloc_size = owned->input.length > 0u ? owned->input.length : 1u;
        ts_napi_free_tracked(env, (void *)(uintptr_t)owned->input.data, alloc_size);
    }
    for (uint32_t index = 0u; index < owned->cli_argument_count; ++index) {
        if (owned->cli_arguments[index].data != NULL) {
            size_t alloc_size = owned->cli_arguments[index].length > 0u ? owned->cli_arguments[index].length : 1u;
            ts_napi_free_tracked(env, (void *)(uintptr_t)owned->cli_arguments[index].data, alloc_size);
        }
    }
    free(owned->cli_arguments);
    free(owned->transitions);
    free(owned->time_zone);
    *owned = (ts_napi_session_owned){0};
}

static ta_tinyscript_status ts_napi_session_destroy(ts_napi_session *wrapper) {
    if (wrapper->closed) return TA_TINYSCRIPT_OK;
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    if (wrapper->session != NULL) {
        status = ta_tinyscript_session_close(wrapper->session);
        if (status != TA_TINYSCRIPT_OK) return status;
        wrapper->session = NULL;
    }
    wrapper->closed = 1u;
    ts_napi_session_free_owned(wrapper->env, &wrapper->owned);
    ts_napi_engine_release(wrapper->engine);
    ts_napi_program_release(wrapper->program);
    wrapper->engine = NULL;
    wrapper->program = NULL;
    return TA_TINYSCRIPT_OK;
}

static void ts_napi_session_finalize(napi_env env, void *data, void *hint) {
    (void)env;
    (void)hint;
    ts_napi_session *wrapper = (ts_napi_session *)data;
    if (wrapper == NULL) return;
    if (!wrapper->closed) {
        ts_napi_session_destroy(wrapper);
    }
    free(wrapper);
}

static ts_napi_session *ts_napi_session_unwrap(napi_env env, napi_value value) {
    bool matched = false;
    if (napi_check_object_type_tag(env, value, &ts_napi_session_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Session handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, value, &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Session handle");
        return NULL;
    }
    ts_napi_session *wrapper = (ts_napi_session *)data;
    if (wrapper->closed || wrapper->session == NULL) {
        napi_throw_type_error(env, NULL, "session is closed");
        return NULL;
    }
    return wrapper;
}

static napi_status ts_napi_read_time_zone(napi_env env, napi_value tz_value, ts_napi_session_owned *owned) {
    napi_valuetype type = napi_undefined;
    napi_status status = napi_typeof(env, tz_value, &type);
    if (status != napi_ok || type == napi_undefined || type == napi_null) return status;

    ts_napi_field initial_field = {"initialOffset", NULL};
    ts_napi_field transitions_field = {"transitions", NULL};
    int32_t initial_offset = 0;
    status = ts_napi_get_named(env, tz_value, &initial_field);
    if (status == napi_ok) status = napi_get_value_int32(env, initial_field.value, &initial_offset);
    if (status == napi_ok) status = ts_napi_get_named(env, tz_value, &transitions_field);
    if (status != napi_ok) return status;

    uint32_t count = 0u;
    napi_valuetype tr_type = napi_undefined;
    status = napi_typeof(env, transitions_field.value, &tr_type);
    if (status != napi_ok) return status;
    if (tr_type != napi_undefined && tr_type != napi_null) {
        status = napi_get_array_length(env, transitions_field.value, &count);
        if (status != napi_ok) return status;
    }

    ta_tinyscript_time_zone *zone = (ta_tinyscript_time_zone *)calloc(1u, sizeof *zone);
    if (zone == NULL) {
        napi_throw_error(env, NULL, "out of memory allocating time zone");
        return napi_pending_exception;
    }
    ta_tinyscript_zone_transition *transitions = NULL;
    if (count > 0u) {
        transitions = (ta_tinyscript_zone_transition *)calloc(count, sizeof *transitions);
        if (transitions == NULL) {
            free(zone);
            napi_throw_error(env, NULL, "out of memory allocating time zone transitions");
            return napi_pending_exception;
        }
        for (uint32_t index = 0u; index < count; ++index) {
            napi_value entry = NULL;
            ts_napi_field instant_field = {"instant", NULL};
            ts_napi_field offset_field = {"offset", NULL};
            status = napi_get_element(env, transitions_field.value, index, &entry);
            if (status == napi_ok) status = ts_napi_get_named(env, entry, &instant_field);
            if (status == napi_ok) status = ts_napi_get_named(env, entry, &offset_field);
            if (status == napi_ok) {
                napi_valuetype instant_type = napi_undefined;
                status = napi_typeof(env, instant_field.value, &instant_type);
                if (status == napi_ok && instant_type == napi_bigint) {
                    bool lossless = false;
                    status = napi_get_value_bigint_int64(env, instant_field.value, &transitions[index].instant, &lossless);
                } else if (status == napi_ok) {
                    double instant_double = 0.0;
                    status = napi_get_value_double(env, instant_field.value, &instant_double);
                    transitions[index].instant = (int64_t)instant_double;
                }
            }
            if (status == napi_ok) status = napi_get_value_int32(env, offset_field.value, &transitions[index].offset);
            if (status != napi_ok) {
                free(transitions);
                free(zone);
                return status;
            }
        }
    }
    zone->transitions = transitions;
    zone->count = count;
    zone->initial_offset = initial_offset;
    owned->time_zone = zone;
    owned->transitions = transitions;
    owned->transition_count = count;
    return napi_ok;
}

static napi_status ts_napi_read_session_inputs(napi_env env, napi_value options, ts_napi_session_owned *owned) {
    ts_napi_field input_field = {"input", NULL};
    ts_napi_field cli_field = {"cliArguments", NULL};
    ts_napi_field tz_field = {"timeZone", NULL};
    napi_status status = ts_napi_get_named(env, options, &input_field);
    if (status == napi_ok) status = ts_napi_get_named(env, options, &cli_field);
    if (status == napi_ok) status = ts_napi_get_named(env, options, &tz_field);
    if (status != napi_ok) return status;

    napi_valuetype input_type = napi_undefined;
    status = napi_typeof(env, input_field.value, &input_type);
    if (status != napi_ok) return status;
    if (input_type != napi_undefined && input_type != napi_null) {
        ta_tinyscript_bytes view = {NULL, 0u};
        status = ts_napi_read_uint8array(env, input_field.value, &view);
        if (status != napi_ok) return status;
        uint8_t *copy = ts_napi_dup_bytes(env, view);
        if (copy == NULL) {
            napi_throw_error(env, NULL, "out of memory copying session input");
            return napi_pending_exception;
        }
        owned->input = (ta_tinyscript_bytes){copy, view.length};
    }

    napi_valuetype cli_type = napi_undefined;
    status = napi_typeof(env, cli_field.value, &cli_type);
    if (status != napi_ok) return status;
    if (cli_type != napi_undefined && cli_type != napi_null) {
        uint32_t count = 0u;
        status = napi_get_array_length(env, cli_field.value, &count);
        if (status != napi_ok) return status;
        if (count > 0u) {
            owned->cli_arguments = (ta_tinyscript_bytes *)calloc(count, sizeof(ta_tinyscript_bytes));
            if (owned->cli_arguments == NULL) {
                napi_throw_error(env, NULL, "out of memory allocating CLI arguments");
                return napi_pending_exception;
            }
            for (uint32_t index = 0u; index < count; ++index) {
                napi_value item = NULL;
                ta_tinyscript_bytes view = {NULL, 0u};
                status = napi_get_element(env, cli_field.value, index, &item);
                if (status == napi_ok) status = ts_napi_read_uint8array(env, item, &view);
                if (status != napi_ok) return status;
                uint8_t *copy = ts_napi_dup_bytes(env, view);
                if (copy == NULL) {
                    napi_throw_error(env, NULL, "out of memory copying CLI argument");
                    return napi_pending_exception;
                }
                owned->cli_arguments[owned->cli_argument_count++] = (ta_tinyscript_bytes){copy, view.length};
            }
        }
    }

    return ts_napi_read_time_zone(env, tz_field.value, owned);
}

static napi_value ts_napi_wrap_session(napi_env env, ts_napi_session *wrapper) {
    napi_value handle = NULL, result = NULL, ok = NULL;
    if (napi_create_object(env, &handle) != napi_ok ||
        napi_type_tag_object(env, handle, &ts_napi_session_tag) != napi_ok ||
        napi_wrap(env, handle, wrapper, ts_napi_session_finalize, NULL, NULL) != napi_ok) {
        ts_napi_session_destroy(wrapper);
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

static napi_value ts_napi_session_open(napi_env env, napi_callback_info info) {
    size_t argc = 3u;
    napi_value args[3] = {NULL, NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 3u) {
        napi_throw_type_error(env, NULL, "sessionOpen requires engine, program, and options");
        return NULL;
    }
    ts_napi_engine *engine = ts_napi_engine_unwrap(env, args[0]);
    if (engine == NULL) return NULL;
    ts_napi_program *program = ts_napi_program_unwrap(env, args[1]);
    if (program == NULL) return NULL;

    uint32_t max_heap_bytes = 0u;
    if (ts_napi_read_u32_prop(env, (ts_napi_field){"maxHeapBytes", args[2]}, &max_heap_bytes) != napi_ok) {
        return NULL;
    }
    ts_napi_session *wrapper = (ts_napi_session *)calloc(1u, sizeof *wrapper);
    if (wrapper == NULL) {
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }
    wrapper->env = env;
    if (ts_napi_read_session_inputs(env, args[2], &wrapper->owned) != napi_ok) {
        ts_napi_session_free_owned(env, &wrapper->owned);
        free(wrapper);
        return NULL;
    }

    ta_tinyscript_session_request request = {
        .program = program->program,
        .engine = engine->engine,
        .workspace = {NULL, max_heap_bytes, 0u},
        .slot_count = 0u,
        .time_zone = wrapper->owned.time_zone,
        .input = wrapper->owned.input,
        .cli_arguments = wrapper->owned.cli_arguments,
        .cli_argument_count = wrapper->owned.cli_argument_count,
    };
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_status status = ta_tinyscript_session_open(&request, &session);
    if (status != TA_TINYSCRIPT_OK) {
        ts_napi_session_free_owned(env, &wrapper->owned);
        free(wrapper);
        napi_value err = NULL;
        return ts_napi_make_status_result(env, status, &err) == napi_ok ? err : NULL;
    }

    wrapper->session = session;
    wrapper->engine = engine;
    wrapper->program = program;
    ts_napi_engine_retain(engine);
    ts_napi_program_retain(program);
    return ts_napi_wrap_session(env, wrapper);
}

static napi_value ts_napi_session_reload(napi_env env, napi_callback_info info) {
    size_t argc = 3u;
    napi_value args[3] = {NULL, NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 3u) {
        napi_throw_type_error(env, NULL, "sessionReload requires engine, program, and options");
        return NULL;
    }
    ts_napi_engine *engine = ts_napi_engine_unwrap(env, args[0]);
    if (engine == NULL) return NULL;
    ts_napi_program *program = ts_napi_program_unwrap(env, args[1]);
    if (program == NULL) return NULL;

    uint32_t max_heap_bytes = 0u;
    ts_napi_field image_field = {"image", NULL};
    ts_napi_field scope_field = {"scopeKey", NULL};
    ts_napi_field tz_field = {"timeZone", NULL};
    if (ts_napi_read_u32_prop(env, (ts_napi_field){"maxHeapBytes", args[2]}, &max_heap_bytes) != napi_ok ||
        ts_napi_get_named(env, args[2], &image_field) != napi_ok ||
        ts_napi_get_named(env, args[2], &scope_field) != napi_ok ||
        ts_napi_get_named(env, args[2], &tz_field) != napi_ok) {
        return NULL;
    }

    ta_tinyscript_bytes image = {NULL, 0u};
    if (ts_napi_read_uint8array(env, image_field.value, &image) != napi_ok) return NULL;

    const uint8_t *scope_key = NULL;
    napi_valuetype scope_type = napi_undefined;
    if (napi_typeof(env, scope_field.value, &scope_type) != napi_ok) return NULL;
    if (scope_type != napi_undefined && scope_type != napi_null) {
        ta_tinyscript_bytes scope_bytes = {NULL, 0u};
        if (ts_napi_read_uint8array(env, scope_field.value, &scope_bytes) != napi_ok) return NULL;
        if (scope_bytes.length != TS_NAPI_SCOPE_KEY_BYTES) {
            napi_throw_type_error(env, NULL, "scopeKey must be 32 bytes");
            return NULL;
        }
        scope_key = scope_bytes.data;
    }

    ts_napi_session *wrapper = (ts_napi_session *)calloc(1u, sizeof *wrapper);
    if (wrapper == NULL) {
        napi_value err = NULL;
        return ts_napi_make_status_result(env, TA_TINYSCRIPT_LIMIT, &err) == napi_ok ? err : NULL;
    }
    wrapper->env = env;
    if (ts_napi_read_time_zone(env, tz_field.value, &wrapper->owned) != napi_ok) {
        ts_napi_session_free_owned(env, &wrapper->owned);
        free(wrapper);
        return NULL;
    }

    ta_tinyscript_reload_request request = {
        .program = program->program,
        .engine = engine->engine,
        .workspace = {NULL, max_heap_bytes, 0u},
        .time_zone = wrapper->owned.time_zone,
        .image = image,
        .scope_key = scope_key,
        .slot_count = 0u,
        .flags = 0u,
    };
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_session_reload(&request, &session, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        napi_value err = NULL;
        ts_napi_error_info err_info = {status, &diagnostic};
        napi_status js_status = ts_napi_make_error_result(env, &err_info, &err);
        ts_napi_session_free_owned(env, &wrapper->owned);
        free(wrapper);
        return js_status == napi_ok ? err : NULL;
    }

    wrapper->session = session;
    wrapper->engine = engine;
    wrapper->program = program;
    ts_napi_engine_retain(engine);
    ts_napi_program_retain(program);
    return ts_napi_wrap_session(env, wrapper);
}

static napi_value ts_napi_session_close(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionClose requires a handle");
        return NULL;
    }
    bool matched = false;
    if (napi_check_object_type_tag(env, args[0], &ts_napi_session_tag, &matched) != napi_ok || !matched) {
        napi_throw_type_error(env, NULL, "expected a native Session handle");
        return NULL;
    }
    void *data = NULL;
    if (napi_unwrap(env, args[0], &data) != napi_ok || data == NULL) {
        napi_throw_type_error(env, NULL, "invalid Session handle");
        return NULL;
    }
    ta_tinyscript_status status = ts_napi_session_destroy((ts_napi_session *)data);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_offload(napi_env env, napi_callback_info info) {
    size_t argc = 2u;
    napi_value args[2] = {NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 2u) {
        napi_throw_type_error(env, NULL, "sessionOffload requires handle and options");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    uint32_t flags = TA_TINYSCRIPT_OFFLOAD_DEFAULT;
    ts_napi_field scope_field = {"scopeKey", NULL};
    if (ts_napi_read_u32_prop(env, (ts_napi_field){"flags", args[1]}, &flags) != napi_ok ||
        ts_napi_get_named(env, args[1], &scope_field) != napi_ok) {
        return NULL;
    }
    const uint8_t *scope_key = NULL;
    napi_valuetype scope_type = napi_undefined;
    if (napi_typeof(env, scope_field.value, &scope_type) != napi_ok) return NULL;
    if (scope_type != napi_undefined && scope_type != napi_null) {
        ta_tinyscript_bytes scope_bytes = {NULL, 0u};
        if (ts_napi_read_uint8array(env, scope_field.value, &scope_bytes) != napi_ok) return NULL;
        if (scope_bytes.length != TS_NAPI_SCOPE_KEY_BYTES) {
            napi_throw_type_error(env, NULL, "scopeKey must be 32 bytes");
            return NULL;
        }
        scope_key = scope_bytes.data;
    }

    ta_tinyscript_offload_request request = {.flags = flags, .scope_key = scope_key};
    ts_napi_buffer out = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    if (ts_napi_buffer_reserve(&out, TS_NAPI_INITIAL_BUFFER_BYTES)) {
        ta_tinyscript_buffer target = {out.data, out.capacity, 0u};
        status = ta_tinyscript_session_offload(wrapper->session, &request, &target);
        if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
            if (ts_napi_buffer_reserve(&out, target.length)) {
                target = (ta_tinyscript_buffer){out.data, out.capacity, 0u};
                status = ta_tinyscript_session_offload(wrapper->session, &request, &target);
            }
        }
        if (status == TA_TINYSCRIPT_OK) out.length = target.length;
    }

    napi_value result = NULL, status_val = NULL, bytes_val = NULL;
    napi_status js_status = napi_create_object(env, &result);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok) {
        if (status == TA_TINYSCRIPT_OK) {
            js_status = ts_napi_make_uint8array(env, (ta_tinyscript_bytes){out.data, out.length}, &bytes_val);
        } else {
            js_status = napi_get_null(env, &bytes_val);
        }
    }
    ts_napi_buffer_free(&out);
    if (js_status == napi_ok) {
        const ts_napi_field fields[] = {{"status", status_val}, {"bytes", bytes_val}, {NULL, NULL}};
        js_status = ts_napi_set_fields(env, result, fields);
    }
    return js_status == napi_ok ? result : NULL;
}

static napi_value ts_napi_session_call(napi_env env, napi_callback_info info) {
    size_t argc = 2u;
    napi_value args[2] = {NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 2u) {
        napi_throw_type_error(env, NULL, "sessionCall requires handle and request");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    ts_napi_field name_field = {"name", NULL};
    ts_napi_field cbor_field = {"cborArgs", NULL};
    uint32_t argument_count = 0u;
    if (ts_napi_get_named(env, args[1], &name_field) != napi_ok ||
        ts_napi_get_named(env, args[1], &cbor_field) != napi_ok ||
        ts_napi_read_u32_prop(env, (ts_napi_field){"argumentCount", args[1]}, &argument_count) != napi_ok) {
        return NULL;
    }
    ta_tinyscript_bytes name_bytes = {NULL, 0u};
    ta_tinyscript_bytes cbor_bytes = {NULL, 0u};
    if (ts_napi_read_uint8array(env, name_field.value, &name_bytes) != napi_ok ||
        ts_napi_read_uint8array(env, cbor_field.value, &cbor_bytes) != napi_ok) {
        return NULL;
    }
    ta_tinyscript_call_request request = {
        .name = {name_bytes.length > 0u ? name_bytes.data : NULL, name_bytes.length},
        .argument_count = argument_count,
        .cbor_args = {cbor_bytes.length > 0u ? cbor_bytes.data : NULL, cbor_bytes.length},
    };
    ta_tinyscript_status status = ta_tinyscript_call(wrapper->session, &request);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_run(napi_env env, napi_callback_info info) {
    size_t argc = 2u;
    napi_value args[2] = {NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 2u) {
        napi_throw_type_error(env, NULL, "sessionRun requires handle and fuel");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    uint64_t fuel = 0u;
    if (ts_napi_read_u64_value(env, args[1], &fuel) != napi_ok) return NULL;

    ta_tinyscript_step step = {0};
    ta_tinyscript_status status = ta_tinyscript_run(wrapper->session, fuel, &step);

    napi_value out = NULL, status_val = NULL, instructions_val = NULL, request_val = NULL, message_val = NULL;
    napi_status js_status = napi_create_object(env, &out);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok) js_status = ts_napi_make_u64_number(env, step.instructions, &instructions_val);
    if (js_status == napi_ok) js_status = ts_napi_make_u64_number(env, step.request, &request_val);
    if (js_status == napi_ok) {
        if (step.message.length > 0u && step.message.data != NULL) {
            js_status = ts_napi_make_uint8array(env, step.message, &message_val);
        } else {
            js_status = napi_get_null(env, &message_val);
        }
    }
    if (js_status == napi_ok) {
        const ts_napi_field fields[] = {
            {"status", status_val},
            {"instructions", instructions_val},
            {"requestID", request_val},
            {"message", message_val},
            {NULL, NULL},
        };
        js_status = ts_napi_set_fields(env, out, fields);
    }
    return js_status == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_reply(napi_env env, napi_callback_info info) {
    size_t argc = 2u;
    napi_value args[2] = {NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 2u) {
        napi_throw_type_error(env, NULL, "sessionReply requires handle and frame");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    ta_tinyscript_bytes frame = {NULL, 0u};
    if (ts_napi_read_uint8array(env, args[1], &frame) != napi_ok) return NULL;
    ta_tinyscript_status status = ta_tinyscript_reply(wrapper->session, frame);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_resume(napi_env env, napi_callback_info info) {
    size_t argc = 2u;
    napi_value args[2] = {NULL, NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 2u) {
        napi_throw_type_error(env, NULL, "sessionResume requires handle and request");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    uint32_t kind = TA_TINYSCRIPT_NEXT;
    uint64_t request_id = 0u;
    ts_napi_field id_field = {"requestID", NULL};
    ts_napi_field cbor_field = {"cbor", NULL};
    if (ts_napi_read_u32_prop(env, (ts_napi_field){"kind", args[1]}, &kind) != napi_ok ||
        ts_napi_get_named(env, args[1], &id_field) != napi_ok ||
        ts_napi_read_u64_value(env, id_field.value, &request_id) != napi_ok ||
        ts_napi_get_named(env, args[1], &cbor_field) != napi_ok) {
        return NULL;
    }
    ta_tinyscript_bytes cbor = {NULL, 0u};
    napi_valuetype cbor_type = napi_undefined;
    if (napi_typeof(env, cbor_field.value, &cbor_type) != napi_ok) return NULL;
    if (cbor_type != napi_undefined && cbor_type != napi_null) {
        if (ts_napi_read_uint8array(env, cbor_field.value, &cbor) != napi_ok) return NULL;
    }
    ta_tinyscript_resume_request request = {
        .kind = kind,
        .request = request_id,
        .cbor = {cbor.length > 0u ? cbor.data : NULL, cbor.length},
    };
    ta_tinyscript_status status = ta_tinyscript_resume(wrapper->session, &request);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_cancel(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionCancel requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    ta_tinyscript_status status = ta_tinyscript_cancel(wrapper->session);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_run_jobs(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionRunJobs requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    ta_tinyscript_status status = ta_tinyscript_run_jobs(wrapper->session);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_end_job(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionEndJob requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    ta_tinyscript_status status = ta_tinyscript_end_job(wrapper->session);
    napi_value out = NULL;
    return napi_create_uint32(env, (uint32_t)status, &out) == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_collect(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionCollect requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;
    ta_tinyscript_collection stats = {0};
    ta_tinyscript_status status = ta_tinyscript_collect(wrapper->session, &stats);
    napi_value out = NULL, status_val = NULL, before_val = NULL, after_val = NULL, handles_val = NULL;
    napi_status js_status = napi_create_object(env, &out);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok) js_status = ts_napi_make_u64_number(env, stats.before_bytes, &before_val);
    if (js_status == napi_ok) js_status = ts_napi_make_u64_number(env, stats.after_bytes, &after_val);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, stats.live_handles, &handles_val);
    if (js_status == napi_ok) {
        const ts_napi_field fields[] = {
            {"status", status_val},
            {"beforeBytes", before_val},
            {"afterBytes", after_val},
            {"liveHandles", handles_val},
            {NULL, NULL},
        };
        js_status = ts_napi_set_fields(env, out, fields);
    }
    return js_status == napi_ok ? out : NULL;
}

static napi_value ts_napi_session_read_result_cbor(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionReadResultCBOR requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    ts_napi_buffer out = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    if (ts_napi_buffer_reserve(&out, TS_NAPI_INITIAL_BUFFER_BYTES)) {
        ta_tinyscript_buffer target = {out.data, out.capacity, 0u};
        status = ta_tinyscript_read_result_cbor(wrapper->session, &target);
        if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
            if (ts_napi_buffer_reserve(&out, target.length)) {
                target = (ta_tinyscript_buffer){out.data, out.capacity, 0u};
                status = ta_tinyscript_read_result_cbor(wrapper->session, &target);
            }
        }
        if (status == TA_TINYSCRIPT_OK) out.length = target.length;
    }

    napi_value result = NULL, status_val = NULL, bytes_val = NULL;
    napi_status js_status = napi_create_object(env, &result);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok) {
        if (status == TA_TINYSCRIPT_OK) {
            js_status = ts_napi_make_uint8array(env, (ta_tinyscript_bytes){out.data, out.length}, &bytes_val);
        } else {
            js_status = napi_get_null(env, &bytes_val);
        }
    }
    ts_napi_buffer_free(&out);
    if (js_status == napi_ok) {
        const ts_napi_field fields[] = {{"status", status_val}, {"bytes", bytes_val}, {NULL, NULL}};
        js_status = ts_napi_set_fields(env, result, fields);
    }
    return js_status == napi_ok ? result : NULL;
}

static napi_value ts_napi_session_read_exception(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionReadException requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    ts_napi_buffer storage_buf = {0};
    ts_napi_buffer utf8_name = {0};
    ts_napi_buffer utf8_message = {0};
    ta_tinyscript_exception exception = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;

    if (ts_napi_buffer_reserve(&storage_buf, TS_NAPI_INITIAL_BUFFER_BYTES)) {
        ta_tinyscript_buffer storage = {storage_buf.data, storage_buf.capacity, 0u};
        status = ta_tinyscript_read_exception(wrapper->session, &storage, &exception);
        if (status == TA_TINYSCRIPT_LIMIT && storage.length > storage.capacity) {
            if (ts_napi_buffer_reserve(&storage_buf, storage.length)) {
                storage = (ta_tinyscript_buffer){storage_buf.data, storage_buf.capacity, 0u};
                status = ta_tinyscript_read_exception(wrapper->session, &storage, &exception);
            }
        }
    }
    if (status == TA_TINYSCRIPT_OK) {
        if (!ts_napi_encode_utf16_to_utf8(exception.name, &utf8_name) ||
            !ts_napi_encode_utf16_to_utf8(exception.message, &utf8_message)) {
            status = TA_TINYSCRIPT_LIMIT;
        }
    }

    napi_value result = NULL, status_val = NULL, name_val = NULL, message_val = NULL;
    napi_value file_val = NULL, line_val = NULL, column_val = NULL;
    napi_status js_status = napi_create_object(env, &result);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok && status == TA_TINYSCRIPT_OK) {
        js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){utf8_name.data, utf8_name.length}, &name_val);
        if (js_status == napi_ok) {
            js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){utf8_message.data, utf8_message.length}, &message_val);
        }
        if (js_status == napi_ok) js_status = ts_napi_make_string_bytes(env, exception.file, &file_val);
        if (js_status == napi_ok) js_status = napi_create_uint32(env, exception.line, &line_val);
        if (js_status == napi_ok) js_status = napi_create_uint32(env, exception.column, &column_val);
        if (js_status == napi_ok) {
            const ts_napi_field fields[] = {
                {"status", status_val},
                {"name", name_val},
                {"message", message_val},
                {"file", file_val},
                {"line", line_val},
                {"column", column_val},
                {NULL, NULL},
            };
            js_status = ts_napi_set_fields(env, result, fields);
        }
    } else if (js_status == napi_ok) {
        const ts_napi_field fields[] = {{"status", status_val}, {NULL, NULL}};
        js_status = ts_napi_set_fields(env, result, fields);
    }

    ts_napi_buffer_free(&utf8_message);
    ts_napi_buffer_free(&utf8_name);
    ts_napi_buffer_free(&storage_buf);
    return js_status == napi_ok ? result : NULL;
}

static napi_value ts_napi_session_read_settled(napi_env env, napi_callback_info info) {
    size_t argc = 1u;
    napi_value args[1] = {NULL};
    if (napi_get_cb_info(env, info, &argc, args, NULL, NULL) != napi_ok || argc < 1u) {
        napi_throw_type_error(env, NULL, "sessionReadSettled requires a handle");
        return NULL;
    }
    ts_napi_session *wrapper = ts_napi_session_unwrap(env, args[0]);
    if (wrapper == NULL) return NULL;

    ts_napi_buffer storage_buf = {0};
    ts_napi_buffer utf8_rname = {0};
    ts_napi_buffer utf8_rmessage = {0};
    ts_napi_buffer utf8_value = {0};
    ta_tinyscript_settled settled = {0};
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;

    if (ts_napi_buffer_reserve(&storage_buf, TS_NAPI_INITIAL_BUFFER_BYTES)) {
        ta_tinyscript_buffer storage = {storage_buf.data, storage_buf.capacity, 0u};
        status = ta_tinyscript_read_settled(wrapper->session, &storage, &settled);
        if (status == TA_TINYSCRIPT_LIMIT && storage.length > storage.capacity) {
            if (ts_napi_buffer_reserve(&storage_buf, storage.length)) {
                storage = (ta_tinyscript_buffer){storage_buf.data, storage_buf.capacity, 0u};
                status = ta_tinyscript_read_settled(wrapper->session, &storage, &settled);
            }
        }
    }

    if (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_UNSUPPORTED) {
        if (!ts_napi_encode_utf16_to_utf8(settled.reason_name, &utf8_rname) ||
            !ts_napi_encode_utf16_to_utf8(settled.reason_message, &utf8_rmessage)) {
            status = TA_TINYSCRIPT_LIMIT;
        } else if (status == TA_TINYSCRIPT_OK && settled.value.kind == TA_TINYSCRIPT_STRING_VALUE) {
            if (!ts_napi_encode_utf16_to_utf8(settled.value.bytes, &utf8_value)) {
                status = TA_TINYSCRIPT_LIMIT;
            }
        }
    }

    napi_value result = NULL, status_val = NULL;
    napi_status js_status = napi_create_object(env, &result);
    if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)status, &status_val);
    if (js_status == napi_ok && (status == TA_TINYSCRIPT_OK || status == TA_TINYSCRIPT_UNSUPPORTED)) {
        napi_value state_val = NULL, kind_val = NULL, num_val = NULL, text_val = NULL, bytes_val = NULL;
        napi_value rname_val = NULL, rmsg_val = NULL;
        js_status = napi_create_uint32(env, settled.state, &state_val);
        if (js_status == napi_ok) js_status = napi_create_uint32(env, (uint32_t)settled.value.kind, &kind_val);
        if (js_status == napi_ok) js_status = napi_create_double(env, settled.value.number, &num_val);
        if (js_status == napi_ok) {
            js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){utf8_rname.data, utf8_rname.length}, &rname_val);
        }
        if (js_status == napi_ok) {
            js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){utf8_rmessage.data, utf8_rmessage.length}, &rmsg_val);
        }
        if (js_status == napi_ok) {
            if (status == TA_TINYSCRIPT_OK && settled.value.kind == TA_TINYSCRIPT_STRING_VALUE) {
                js_status = ts_napi_make_string_bytes(env, (ta_tinyscript_bytes){utf8_value.data, utf8_value.length}, &text_val);
            } else {
                js_status = napi_get_null(env, &text_val);
            }
        }
        if (js_status == napi_ok) {
            if (status == TA_TINYSCRIPT_OK &&
                (settled.value.kind == TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE ||
                 settled.value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE)) {
                js_status = ts_napi_make_uint8array(env, settled.value.bytes, &bytes_val);
            } else {
                js_status = napi_get_null(env, &bytes_val);
            }
        }
        if (js_status == napi_ok) {
            const ts_napi_field fields[] = {
                {"status", status_val},
                {"state", state_val},
                {"kind", kind_val},
                {"number", num_val},
                {"text", text_val},
                {"bytes", bytes_val},
                {"reasonName", rname_val},
                {"reasonMessage", rmsg_val},
                {NULL, NULL},
            };
            js_status = ts_napi_set_fields(env, result, fields);
        }
    } else if (js_status == napi_ok) {
        const ts_napi_field fields[] = {{"status", status_val}, {NULL, NULL}};
        js_status = ts_napi_set_fields(env, result, fields);
    }

    ts_napi_buffer_free(&utf8_value);
    ts_napi_buffer_free(&utf8_rmessage);
    ts_napi_buffer_free(&utf8_rname);
    ts_napi_buffer_free(&storage_buf);
    return js_status == napi_ok ? result : NULL;
}

napi_status ts_napi_session_define(napi_env env, napi_value exports) {
    const napi_property_descriptor properties[] = {
        {"sessionOpen", NULL, ts_napi_session_open, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionReload", NULL, ts_napi_session_reload, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionClose", NULL, ts_napi_session_close, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionOffload", NULL, ts_napi_session_offload, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionCall", NULL, ts_napi_session_call, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionRun", NULL, ts_napi_session_run, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionReply", NULL, ts_napi_session_reply, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionResume", NULL, ts_napi_session_resume, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionCancel", NULL, ts_napi_session_cancel, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionRunJobs", NULL, ts_napi_session_run_jobs, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionEndJob", NULL, ts_napi_session_end_job, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionCollect", NULL, ts_napi_session_collect, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionReadResultCBOR", NULL, ts_napi_session_read_result_cbor, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionReadException", NULL, ts_napi_session_read_exception, NULL, NULL, NULL, napi_enumerable, NULL},
        {"sessionReadSettled", NULL, ts_napi_session_read_settled, NULL, NULL, NULL, napi_enumerable, NULL},
    };
    return napi_define_properties(env, exports, sizeof properties / sizeof properties[0], properties);
}
