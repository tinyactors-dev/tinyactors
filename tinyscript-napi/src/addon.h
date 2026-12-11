/* Internal declarations for the @tinyactors/tinyscript native Node-API addon.
 * Calls only tinyscript/include/tinyscript.h and <node_api.h>. Every C function
 * takes at most three parameters and there are no mutable globals. */
#ifndef TA_TINYSCRIPT_NAPI_H
#define TA_TINYSCRIPT_NAPI_H

#include <node_api.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "tinyscript.h"

enum {
    TS_NAPI_INITIAL_BUFFER_BYTES = 4096u,
    TS_NAPI_DEFAULT_ENGINE_WORKSPACE = 512u * 1024u,
    TS_NAPI_MIN_ENGINE_WORKSPACE = 256u * 1024u,
    TS_NAPI_DEFAULT_HOST_PACKET = 64u * 1024u,
    TS_NAPI_DEFAULT_HOST_SCRATCH = 512u * 1024u,
    TS_NAPI_SCOPE_KEY_BYTES = 32u
};

/* Per-environment state stored via napi_set_instance_data (safe across worker threads). */
typedef struct {
    napi_env env;
    ta_tinyscript_allocator allocator;
} ts_napi_instance;

/* Wrapped Program handle (tracks open sessions + finalizer so GC order is always safe). */
typedef struct {
    napi_env env;
    ta_tinyscript_program *program;
    uint8_t *image;
    size_t image_length;
    uint32_t open_sessions;
    uint32_t closed;
    uint32_t finalized;
} ts_napi_program;

/* Wrapped Engine handle (tracks open sessions + finalizer so GC order is always safe). */
typedef struct {
    napi_env env;
    ta_tinyscript_engine *engine;
    uint8_t *workspace;
    size_t workspace_length;
    uint32_t open_sessions;
    uint32_t closed;
    uint32_t finalized;
} ts_napi_engine;

/* Owned per-session copies that must outlive the ta_tinyscript_session. */
typedef struct {
    ta_tinyscript_bytes input;
    ta_tinyscript_bytes *cli_arguments;
    uint32_t cli_argument_count;
    ta_tinyscript_time_zone *time_zone;
    ta_tinyscript_zone_transition *transitions;
    uint32_t transition_count;
} ts_napi_session_owned;

/* Wrapped Session handle. */
typedef struct {
    napi_env env;
    ta_tinyscript_session *session;
    ts_napi_engine *engine;
    ts_napi_program *program;
    ts_napi_session_owned owned;
    uint32_t closed;
} ts_napi_session;

typedef struct {
    const char *name;
    napi_value value;
} ts_napi_field;

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
} ts_napi_buffer;

typedef struct {
    ta_tinyscript_status status;
    const ta_tinyscript_diagnostic *diagnostic;
} ts_napi_error_info;

/* ---- module.c: allocator, instance, value & object helpers -------------- */

ts_napi_instance *ts_napi_instance_of(napi_env env);
ta_tinyscript_allocator ts_napi_allocator(napi_env env);
void *ts_napi_alloc_tracked(napi_env env, size_t size);
void ts_napi_free_tracked(napi_env env, void *pointer, size_t size);
uint8_t *ts_napi_dup_bytes(napi_env env, ta_tinyscript_bytes source);

napi_status ts_napi_set_fields(napi_env env, napi_value object, const ts_napi_field *fields);
napi_status ts_napi_make_uint8array(napi_env env, ta_tinyscript_bytes bytes, napi_value *out);
napi_status ts_napi_read_uint8array(napi_env env, napi_value value, ta_tinyscript_bytes *out);
napi_status ts_napi_get_named(napi_env env, napi_value object, ts_napi_field *field);
napi_status ts_napi_read_u32_prop(napi_env env, ts_napi_field query, uint32_t *out);
napi_status ts_napi_read_u64_value(napi_env env, napi_value value, uint64_t *out);
napi_status ts_napi_make_u64_number(napi_env env, uint64_t value, napi_value *out);
napi_status ts_napi_make_string_bytes(napi_env env, ta_tinyscript_bytes bytes, napi_value *out);
napi_status ts_napi_make_error_result(napi_env env, const ts_napi_error_info *error, napi_value *out);
napi_status ts_napi_make_status_result(napi_env env, ta_tinyscript_status status, napi_value *out);

bool ts_napi_buffer_reserve(ts_napi_buffer *buffer, size_t need);
void ts_napi_buffer_free(ts_napi_buffer *buffer);
bool ts_napi_encode_utf16_to_utf8(ta_tinyscript_bytes units, ts_napi_buffer *out);

/* ---- program.c ---------------------------------------------------------- */

napi_status ts_napi_program_define(napi_env env, napi_value exports);
ts_napi_program *ts_napi_program_unwrap(napi_env env, napi_value value);
void ts_napi_program_retain(ts_napi_program *program);
void ts_napi_program_release(ts_napi_program *program);

/* ---- engine.c ----------------------------------------------------------- */

napi_status ts_napi_engine_define(napi_env env, napi_value exports);
ts_napi_engine *ts_napi_engine_unwrap(napi_env env, napi_value value);
void ts_napi_engine_retain(ts_napi_engine *engine);
void ts_napi_engine_release(ts_napi_engine *engine);

/* ---- compile.c ---------------------------------------------------------- */

napi_status ts_napi_compile_define(napi_env env, napi_value exports);

/* ---- session.c ---------------------------------------------------------- */

napi_status ts_napi_session_define(napi_env env, napi_value exports);

#endif
