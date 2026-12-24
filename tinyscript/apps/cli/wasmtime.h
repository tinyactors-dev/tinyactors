/* The CLI's WebAssembly executor. No Wasmtime types escape this host adapter. */
#ifndef TINYSCRIPT_CLI_WASMTIME_H
#define TINYSCRIPT_CLI_WASMTIME_H

#include "tinyscript.h"

typedef struct {
    /* Borrowed for the run. In a merged image runtime is the complete image and module is its
     * non-executable tinyscript.metadata section; otherwise these are separate WASM binaries. */
    ta_tinyscript_bytes runtime, module;
    /* CBOR setup values, borrowed for the run. An empty global_export skips global binding. */
    ta_tinyscript_bytes arguments, global_name;
    const char *global_export;
    int merged;
    size_t max_memory;
    uint64_t fuel;
    void *context;
    /* Answer a host frame into reply (empty for notifications). Views last only for the callback;
     * callbacks must not re-enter WASM. A refusal is 0, never a truncated reply. */
    int (*service)(void *context, ta_tinyscript_bytes frame, ta_tinyscript_buffer *reply);
    /* The next timer or atomic reply for scope (the adapter's instance identity): 1, 0 when
     * none remains, -1 on failure. Used both inside service polls and between engine calls. */
    int (*next)(void *context, const void *scope, ta_tinyscript_buffer *reply);
    /* Write the final value using the CLI's existing CBOR result writer. */
    int (*result)(void *context, ta_tinyscript_bytes value);
} ta_cli_wasmtime_request;

/* Returns the CLI exit code; reports engine/runtime failures on standard error. */
int ta_cli_wasmtime_run(const ta_cli_wasmtime_request *request);

#endif
