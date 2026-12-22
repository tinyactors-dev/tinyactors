/* The suites' bytecode interpreter, deliberately separate from the compiled guest runtime.
 * Link src/builtins-bc.c, never tools/wasm-runtime/builtins.c: a TypeScript built-in executes
 * register code here just as the program does. One instance belongs to one program run. */
#include "runtime.h"
#include "memory.h"

enum { TA_RUN_EXECUTOR_BYTES = 384 * 1024, TA_RUN_TRANSPORT_BYTES = 64 * 1024 };
static const size_t TA_RUN_HEAP_CAP = (size_t)2 << 30;
static const uint64_t TA_RUN_SLICE = UINT64_C(1000000000);

/* The host copies an image or reply into this instance and copies output before its next read.
 * The instance owns all storage until it is discarded; the interpreter never calls the guest
 * runtime's service/link/execute imports. */
static struct {
    ta_tinyscript_session *invocation;
    ta_tinyscript_step outcome;
    ta_buffer output;
} ta_run;

__attribute__((export_name("ta_wasm_host_allocate"))) void *ta_wasm_host_allocate(uint32_t size)
{
    return ta_host_allocate(NULL, size, 8);
}

__attribute__((export_name("ta_wasm_host_result_bytes"))) const uint8_t *ta_wasm_host_result_bytes(void)
{
    return ta_run.output.data;
}

__attribute__((export_name("ta_wasm_host_result_length"))) uint32_t ta_wasm_host_result_length(void)
{
    return (uint32_t)ta_run.output.length;
}

/* Start the top level, then main; a program without main runs its top level alone. */
__attribute__((export_name("ta_wasm_run_open"))) uint32_t ta_wasm_run_open(const uint8_t *image, uint32_t length)
{
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_status status = ta_tinyscript_program_open(&(ta_tinyscript_program_request){
        .image = {image, length}, .allocator = ta_host_allocator}, &program, NULL);
    if (status != TA_TINYSCRIPT_OK) return status;
    ta_tinyscript_engine *executor = NULL;
    void *workspace = ta_host_allocate(NULL, TA_RUN_EXECUTOR_BYTES, 8);
    if (!workspace) return TA_TINYSCRIPT_LIMIT;
    status = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
        .workspace = {workspace, TA_RUN_EXECUTOR_BYTES, 0},
        .allocator = ta_host_allocator, .compile_cache_bytes = (size_t)32 << 20,
        .host_packet = {NULL, TA_RUN_TRANSPORT_BYTES, 0}, .host_scratch = {NULL, TA_RUN_TRANSPORT_BYTES, 0}},
        &executor);
    if (status != TA_TINYSCRIPT_OK) return status;
    status = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = program, .engine = executor,
        .workspace = {NULL, TA_RUN_HEAP_CAP, 0}}, &ta_run.invocation);
    if (status != TA_TINYSCRIPT_OK) return status;
    status = ta_tinyscript_call(ta_run.invocation, &(ta_tinyscript_call_request){.name = {(const uint8_t *)"main", 4}});
    return status == TA_TINYSCRIPT_INVALID ? ta_tinyscript_call(ta_run.invocation, &(ta_tinyscript_call_request){0}) : status;
}

__attribute__((export_name("ta_wasm_run_step"))) uint32_t ta_wasm_run_step(void)
{
    return ta_tinyscript_run(ta_run.invocation, TA_RUN_SLICE, &ta_run.outcome);
}

/* The frame the run stopped at (EFFECT or NOTIFY), or an unsupported operation's reason. */
__attribute__((export_name("ta_wasm_run_message"))) const uint8_t *ta_wasm_run_message(void)
{
    return ta_run.outcome.message.data;
}

__attribute__((export_name("ta_wasm_run_message_length"))) uint32_t ta_wasm_run_message_length(void)
{
    return (uint32_t)ta_run.outcome.message.length;
}

__attribute__((export_name("ta_wasm_run_has_result"))) uint32_t ta_wasm_run_has_result(void)
{
    return ta_run.outcome.has_result;
}

__attribute__((export_name("ta_wasm_run_reply"))) uint32_t ta_wasm_run_reply(const uint8_t *frame, uint32_t length)
{
    return ta_tinyscript_reply(ta_run.invocation, (ta_bytes){frame, length});
}

/* After DONE, run the jobs a late reply queued, then step again. */
__attribute__((export_name("ta_wasm_run_jobs"))) uint32_t ta_wasm_run_jobs(void)
{
    return ta_tinyscript_run_jobs(ta_run.invocation);
}

/* A DONE run's result as CBOR at ta_wasm_host_result_bytes. */
__attribute__((export_name("ta_wasm_run_result"))) uint32_t ta_wasm_run_result(void)
{
    ta_tinyscript_status status;
    size_t size = 4096;
    do {
        ta_host_release(NULL, ta_run.output.data, ta_run.output.capacity);
        ta_run.output = (ta_buffer){ta_host_allocate(NULL, size, 8), size, 0};
        if (!ta_run.output.data) return TA_TINYSCRIPT_LIMIT;
        status = ta_tinyscript_read_result_cbor(ta_run.invocation, &ta_run.output);
        if (status == TA_TINYSCRIPT_LIMIT && ta_run.output.length > size) size = ta_run.output.length;
        else size *= 2;
    } while (status == TA_TINYSCRIPT_LIMIT && size <= ((size_t)1 << 30));
    return status;
}

/* A THROWN run's exception: name byte length (4 bytes little endian), then name and message as
 * UTF-16LE, empty for a thrown primitive. */
__attribute__((export_name("ta_wasm_run_exception"))) uint32_t ta_wasm_run_exception(void)
{
    ta_tinyscript_exception exception;
    ta_buffer storage = {0};
    ta_tinyscript_status status = ta_tinyscript_read_exception(ta_run.invocation, &storage, &exception);
    if (status == TA_TINYSCRIPT_LIMIT) {
        storage = (ta_buffer){ta_host_allocate(NULL, storage.length, 8), storage.length, 0};
        status = storage.data ? ta_tinyscript_read_exception(ta_run.invocation, &storage, &exception) : TA_TINYSCRIPT_LIMIT;
    }
    if (status != TA_TINYSCRIPT_OK) {
        ta_host_release(NULL, storage.data, storage.capacity);
        return status;
    }
    size_t size = 4 + exception.name.length + exception.message.length;
    ta_host_release(NULL, ta_run.output.data, ta_run.output.capacity);
    ta_run.output = (ta_buffer){ta_host_allocate(NULL, size, 8), size, size};
    if (!ta_run.output.data) {
        ta_host_release(NULL, storage.data, storage.capacity);
        return TA_TINYSCRIPT_LIMIT;
    }
    uint32_t name = (uint32_t)exception.name.length;
    for (uint32_t i = 0; i < 4; ++i) ta_run.output.data[i] = (uint8_t)(name >> (8 * i));
    __builtin_memmove(ta_run.output.data + 4, exception.name.data, exception.name.length);
    __builtin_memmove(ta_run.output.data + 4 + name, exception.message.data, exception.message.length);
    ta_host_release(NULL, storage.data, storage.capacity);
    return TA_TINYSCRIPT_OK;
}
