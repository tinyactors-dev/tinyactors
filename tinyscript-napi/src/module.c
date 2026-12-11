/* Module entry point, per-environment allocator, and Node-API helpers for
 * @tinyactors/tinyscript's native Node-API addon. */
#include "addon.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

/* ---- allocator tracked with napi_adjust_external_memory ----------------- */

static void *ts_napi_allocator_alloc(void *context, size_t size, size_t alignment) {
    assert(alignment <= 8u);
    (void)alignment;
    void *block = malloc(size > 0u ? size : 1u);
    if (block != NULL && size > 0u) {
        int64_t total = 0;
        napi_adjust_external_memory((napi_env)context, (int64_t)size, &total);
    }
    return block;
}

static void ts_napi_allocator_release(void *context, void *pointer, size_t size) {
    if (pointer == NULL) return;
    free(pointer);
    if (size > 0u) {
        int64_t total = 0;
        napi_adjust_external_memory((napi_env)context, -(int64_t)size, &total);
    }
}

ta_tinyscript_allocator ts_napi_allocator(napi_env env) {
    return (ta_tinyscript_allocator){env, ts_napi_allocator_alloc, ts_napi_allocator_release};
}

void *ts_napi_alloc_tracked(napi_env env, size_t size) {
    void *block = malloc(size > 0u ? size : 1u);
    if (block != NULL && size > 0u) {
        int64_t total = 0;
        napi_adjust_external_memory(env, (int64_t)size, &total);
    }
    return block;
}

void ts_napi_free_tracked(napi_env env, void *pointer, size_t size) {
    if (pointer == NULL) return;
    free(pointer);
    if (size > 0u) {
        int64_t total = 0;
        napi_adjust_external_memory(env, -(int64_t)size, &total);
    }
}

uint8_t *ts_napi_dup_bytes(napi_env env, ta_tinyscript_bytes source) {
    size_t alloc_size = source.length > 0u ? source.length : 1u;
    uint8_t *copy = (uint8_t *)ts_napi_alloc_tracked(env, alloc_size);
    if (copy == NULL) return NULL;
    if (source.length > 0u && source.data != NULL) {
        memcpy(copy, source.data, source.length);
    }
    return copy;
}

/* ---- growable native scratch buffer ------------------------------------- */

bool ts_napi_buffer_reserve(ts_napi_buffer *buffer, size_t need) {
    if (need <= buffer->capacity) return true;
    size_t capacity = buffer->capacity < TS_NAPI_INITIAL_BUFFER_BYTES ? TS_NAPI_INITIAL_BUFFER_BYTES : buffer->capacity;
    while (capacity < need) {
        if (capacity > ((size_t)1u << 29u)) {
            capacity = need;
            break;
        }
        capacity *= 2u;
    }
    uint8_t *grown = (uint8_t *)realloc(buffer->data, capacity);
    if (grown == NULL) return false;
    buffer->data = grown;
    buffer->capacity = capacity;
    return true;
}

void ts_napi_buffer_free(ts_napi_buffer *buffer) {
    free(buffer->data);
    *buffer = (ts_napi_buffer){0};
}

bool ts_napi_encode_utf16_to_utf8(ta_tinyscript_bytes units, ts_napi_buffer *out) {
    out->length = 0u;
    if (units.length == 0u) return true;
    if (!ts_napi_buffer_reserve(out, units.length + 16u)) return false;
    ta_tinyscript_buffer target = {out->data, out->capacity, 0u};
    ta_tinyscript_status status = ta_tinyscript_encode_utf8(units, &target);
    if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
        if (!ts_napi_buffer_reserve(out, target.length)) return false;
        target = (ta_tinyscript_buffer){out->data, out->capacity, 0u};
        status = ta_tinyscript_encode_utf8(units, &target);
    }
    if (status != TA_TINYSCRIPT_OK) return false;
    out->length = target.length;
    return true;
}

/* ---- Node-API value helpers --------------------------------------------- */

napi_status ts_napi_set_fields(napi_env env, napi_value object, const ts_napi_field *fields) {
    for (const ts_napi_field *entry = fields; entry->name != NULL; ++entry) {
        napi_status status = napi_set_named_property(env, object, entry->name, entry->value);
        if (status != napi_ok) return status;
    }
    return napi_ok;
}

napi_status ts_napi_make_uint8array(napi_env env, ta_tinyscript_bytes bytes, napi_value *out) {
    void *data = NULL;
    napi_value arraybuffer = NULL;
    napi_status status = napi_create_arraybuffer(env, bytes.length, &data, &arraybuffer);
    if (status != napi_ok) return status;
    if (bytes.length > 0u && bytes.data != NULL) {
        memcpy(data, bytes.data, bytes.length);
    }
    return napi_create_typedarray(env, napi_uint8_array, bytes.length, arraybuffer, 0u, out);
}

napi_status ts_napi_read_uint8array(napi_env env, napi_value value, ta_tinyscript_bytes *out) {
    bool is_typed = false;
    napi_status status = napi_is_typedarray(env, value, &is_typed);
    if (status != napi_ok) return status;
    if (!is_typed) {
        napi_throw_type_error(env, NULL, "expected a Uint8Array");
        return napi_pending_exception;
    }
    napi_typedarray_type type = napi_int8_array;
    size_t length = 0u;
    void *data = NULL;
    status = napi_get_typedarray_info(env, value, &type, &length, &data, NULL, NULL);
    if (status != napi_ok) return status;
    if (type != napi_uint8_array) {
        napi_throw_type_error(env, NULL, "expected a Uint8Array");
        return napi_pending_exception;
    }
    out->data = (const uint8_t *)data;
    out->length = length;
    return napi_ok;
}

napi_status ts_napi_get_named(napi_env env, napi_value object, ts_napi_field *field) {
    return napi_get_named_property(env, object, field->name, &field->value);
}

napi_status ts_napi_read_u32_prop(napi_env env, ts_napi_field query, uint32_t *out) {
    napi_value value = NULL;
    napi_status status = napi_get_named_property(env, query.value, query.name, &value);
    if (status != napi_ok) return status;
    napi_valuetype type = napi_undefined;
    status = napi_typeof(env, value, &type);
    if (status != napi_ok) return status;
    if (type == napi_undefined || type == napi_null) {
        *out = 0u;
        return napi_ok;
    }
    return napi_get_value_uint32(env, value, out);
}

napi_status ts_napi_read_u64_value(napi_env env, napi_value value, uint64_t *out) {
    napi_valuetype type = napi_undefined;
    napi_status status = napi_typeof(env, value, &type);
    if (status != napi_ok) return status;
    if (type == napi_bigint) {
        bool lossless = false;
        status = napi_get_value_bigint_uint64(env, value, out, &lossless);
        if (status != napi_ok) return status;
        if (!lossless) {
            napi_throw_type_error(env, NULL, "value must fit in uint64");
            return napi_pending_exception;
        }
        return napi_ok;
    }
    if (type == napi_number) {
        double number = 0.0;
        status = napi_get_value_double(env, value, &number);
        if (status != napi_ok) return status;
        if (number < 0.0 || number > 9007199254740991.0) {
            napi_throw_type_error(env, NULL, "value must be a non-negative safe integer");
            return napi_pending_exception;
        }
        *out = (uint64_t)number;
        return napi_ok;
    }
    napi_throw_type_error(env, NULL, "expected an integer or bigint");
    return napi_pending_exception;
}

napi_status ts_napi_make_u64_number(napi_env env, uint64_t value, napi_value *out) {
    if (value <= 9007199254740991ull) {
        return napi_create_double(env, (double)value, out);
    }
    return napi_create_bigint_uint64(env, value, out);
}

napi_status ts_napi_make_string_bytes(napi_env env, ta_tinyscript_bytes bytes, napi_value *out) {
    if (bytes.length == 0u || bytes.data == NULL) {
        return napi_create_string_utf8(env, "", 0u, out);
    }
    return napi_create_string_utf8(env, (const char *)bytes.data, bytes.length, out);
}

napi_status ts_napi_make_error_result(napi_env env, const ts_napi_error_info *error, napi_value *out) {
    napi_value object = NULL, ok = NULL, status_val = NULL, source_val = NULL, offset_val = NULL;
    napi_value message_val = NULL, name_val = NULL;
    const ta_tinyscript_diagnostic *diag = error->diagnostic;
    const char *message = (diag != NULL && diag->message != NULL) ? diag->message : "";
    ta_tinyscript_bytes name = diag != NULL ? diag->name : (ta_tinyscript_bytes){NULL, 0u};

    napi_status status = napi_create_object(env, &object);
    if (status == napi_ok) status = napi_get_boolean(env, false, &ok);
    if (status == napi_ok) status = napi_create_uint32(env, (uint32_t)error->status, &status_val);
    if (status == napi_ok) status = napi_create_uint32(env, diag != NULL ? diag->source : 0u, &source_val);
    if (status == napi_ok) status = napi_create_uint32(env, diag != NULL ? diag->offset : 0u, &offset_val);
    if (status == napi_ok) status = napi_create_string_utf8(env, message, strlen(message), &message_val);
    if (status == napi_ok) status = ts_napi_make_string_bytes(env, name, &name_val);
    if (status == napi_ok) {
        const ts_napi_field fields[] = {
            {"ok", ok},
            {"status", status_val},
            {"source", source_val},
            {"offset", offset_val},
            {"message", message_val},
            {"name", name_val},
            {NULL, NULL},
        };
        status = ts_napi_set_fields(env, object, fields);
    }
    if (status == napi_ok) *out = object;
    return status;
}

napi_status ts_napi_make_status_result(napi_env env, ta_tinyscript_status code, napi_value *out) {
    napi_value object = NULL, ok = NULL, status_val = NULL;
    napi_status status = napi_create_object(env, &object);
    if (status == napi_ok) status = napi_get_boolean(env, false, &ok);
    if (status == napi_ok) status = napi_create_uint32(env, (uint32_t)code, &status_val);
    if (status == napi_ok) {
        const ts_napi_field fields[] = {{"ok", ok}, {"status", status_val}, {NULL, NULL}};
        status = ts_napi_set_fields(env, object, fields);
    }
    if (status == napi_ok) *out = object;
    return status;
}

/* ---- version & per-environment instance --------------------------------- */

static napi_value ts_napi_version(napi_env env, napi_callback_info info) {
    (void)info;
    ta_tinyscript_version_number ver = ta_tinyscript_version();
    uint32_t protocol = ta_tinyscript_host_protocol_version();
    napi_value object = NULL, major = NULL, minor = NULL, patch = NULL, proto = NULL;
    napi_status status = napi_create_object(env, &object);
    if (status == napi_ok) status = napi_create_uint32(env, ver.major, &major);
    if (status == napi_ok) status = napi_create_uint32(env, ver.minor, &minor);
    if (status == napi_ok) status = napi_create_uint32(env, ver.patch, &patch);
    if (status == napi_ok) status = napi_create_uint32(env, protocol, &proto);
    if (status == napi_ok) {
        const ts_napi_field fields[] = {
            {"major", major},
            {"minor", minor},
            {"patch", patch},
            {"hostProtocolVersion", proto},
            {NULL, NULL},
        };
        status = ts_napi_set_fields(env, object, fields);
    }
    return status == napi_ok ? object : NULL;
}

ts_napi_instance *ts_napi_instance_of(napi_env env) {
    void *data = NULL;
    if (napi_get_instance_data(env, &data) != napi_ok || data == NULL) {
        napi_throw_error(env, NULL, "@tinyactors/tinyscript native addon is not initialized in this environment");
        return NULL;
    }
    return (ts_napi_instance *)data;
}

static void ts_napi_instance_finalize(napi_env env, void *data, void *hint) {
    (void)env;
    (void)hint;
    free(data);
}

static napi_value ts_napi_module_init(napi_env env, napi_value exports) {
    ts_napi_instance *instance = (ts_napi_instance *)calloc(1u, sizeof *instance);
    if (instance == NULL) {
        napi_throw_error(env, NULL, "@tinyactors/tinyscript: out of memory");
        return NULL;
    }
    instance->env = env;
    instance->allocator = ts_napi_allocator(env);
    if (napi_set_instance_data(env, instance, ts_napi_instance_finalize, NULL) != napi_ok) {
        free(instance);
        napi_throw_error(env, NULL, "@tinyactors/tinyscript: napi_set_instance_data failed");
        return NULL;
    }
    const napi_property_descriptor properties[] = {
        {"version", NULL, ts_napi_version, NULL, NULL, NULL, napi_enumerable, NULL},
    };
    if (napi_define_properties(env, exports, 1u, properties) != napi_ok ||
        ts_napi_compile_define(env, exports) != napi_ok ||
        ts_napi_program_define(env, exports) != napi_ok ||
        ts_napi_engine_define(env, exports) != napi_ok ||
        ts_napi_session_define(env, exports) != napi_ok) {
        return NULL;
    }
    return exports;
}

NAPI_MODULE_INIT() {
    return ts_napi_module_init(env, exports);
}
