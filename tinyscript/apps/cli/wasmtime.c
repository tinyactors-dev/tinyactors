#include "wasmtime.h"
#include "agents.h"

#include <wasmtime.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Wasmtime v51's documented store default, not a separate CLI quota (wasmtime/store.h). */
enum { TA_CLI_WASM_INSTANCE_LIMIT = 10000 };

typedef struct ta_cli_wasm_linked {
    struct ta_cli_wasm_linked *next;
    uint32_t identity;
    wasmtime_instance_t instance;
} ta_cli_wasm_linked;

typedef struct {
    const ta_cli_wasmtime_request *request;
    wasm_engine_t *engine;
    wasmtime_store_t *store;
    wasmtime_context_t *context;
    wasmtime_linker_t *linker;
    wasmtime_module_t *runtime_module, *program_module;
    wasmtime_instance_t runtime, program;
    wasmtime_memory_t memory;
    wasmtime_error_t *error;
    wasm_trap_t *trap;
    const char *failure;
    uint32_t status;
    int ready;
    int reported;
    ta_cli_wasm_linked *linked;
} ta_cli_wasmtime;

typedef struct {
    const wasmtime_instance_t *instance; /* NULL selects the runtime. */
    const char *name;
    const wasmtime_val_t *arguments;
    size_t count;
    wasmtime_val_t *result;
} ta_cli_wasm_call_request;

typedef struct { uint32_t offset; size_t length; } ta_cli_wasm_range;

static int ta_cli_wasm_fail(ta_cli_wasmtime *host, const char *failure)
{
    if (!host->failure) host->failure = failure;
    return 0;
}

static wasmtime_val_t ta_cli_wasm_i32(uint32_t value)
{
    int32_t signed_value;
    memcpy(&signed_value, &value, sizeof value);
    return (wasmtime_val_t){.kind = WASMTIME_I32, .of.i32 = signed_value};
}

static int ta_cli_wasm_export(ta_cli_wasmtime *host, const ta_cli_wasm_call_request *call, wasmtime_extern_t *item)
{
    return wasmtime_instance_export_get(host->context, call->instance ? call->instance : &host->runtime,
        call->name, strlen(call->name), item);
}

/* Calls here return only scalar lanes; all references are installed directly in tables. */
static int ta_cli_wasm_call(ta_cli_wasmtime *host, const ta_cli_wasm_call_request *call)
{
    wasmtime_extern_t item;
    if (!ta_cli_wasm_export(host, call, &item)) return ta_cli_wasm_fail(host, call->name);
    if (item.kind != WASMTIME_EXTERN_FUNC) {
        wasmtime_extern_delete(&item);
        return ta_cli_wasm_fail(host, "expected a WebAssembly function export");
    }
    host->error = wasmtime_func_call(host->context, &item.of.func, call->arguments, call->count,
        call->result, call->result ? 1 : 0, &host->trap);
    wasmtime_extern_delete(&item);
    if (host->error || host->trap || wasmtime_context_has_exception(host->context))
        return ta_cli_wasm_fail(host, call->name);
    return 1;
}

static int ta_cli_wasm_number(ta_cli_wasmtime *host, const char *name, uint32_t *value)
{
    wasmtime_val_t result;
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = name, .result = &result})) return 0;
    if (result.kind != WASMTIME_I32) {
        wasmtime_val_unroot(&result);
        return ta_cli_wasm_fail(host, "expected an i32 runtime result");
    }
    *value = (uint32_t)result.of.i32;
    return 1;
}

/* A memory view is acquired afresh after every WASM call (memory.grow may relocate it). */
static uint8_t *ta_cli_wasm_memory(ta_cli_wasmtime *host, ta_cli_wasm_range range)
{
    size_t offset = range.offset;
    size_t size = wasmtime_memory_data_size(host->context, &host->memory);
    if (offset > size || range.length > size - offset) {
        ta_cli_wasm_fail(host, "runtime memory range is out of bounds");
        return NULL;
    }
    return wasmtime_memory_data(host->context, &host->memory) + offset;
}

static uint32_t ta_cli_wasm_read_word(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
}

static void ta_cli_wasm_write_word(uint8_t *bytes, uint32_t value)
{
    for (uint32_t index = 0; index < 4; ++index) bytes[index] = (uint8_t)(value >> (index * 8));
}

/* Resolve the wasm32 shared descriptor named by the protocol's shared value. Only offsets and
 * ids survive this callback: memory.grow can move the native view before the next service. */
static int ta_cli_wasm_atomics(ta_cli_wasmtime *host, const ta_wire_frame *frame, ta_tinyscript_buffer *reply)
{
    ta_bytes arguments = frame->arguments;
    uint64_t count, tag, items, id;
    if (!ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &count) || count < 3 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_TAG, &tag) || tag != TA_CBOR_TAG_SHARED ||
        !ta_cbor_read_head(&arguments, TA_CBOR_ARRAY, &items) || items != 1 ||
        !ta_cbor_read_head(&arguments, TA_CBOR_UNSIGNED, &id)) return 0;
    uint32_t descriptor = (uint32_t)id;
    if (!descriptor || descriptor % 8) return 0;
    const uint8_t *bytes = ta_cli_wasm_memory(host, (ta_cli_wasm_range){descriptor, 28});
    if (!bytes) return 0;
    uint64_t named = (uint64_t)ta_cli_wasm_read_word(bytes + 16) | (uint64_t)ta_cli_wasm_read_word(bytes + 20) << 32;
    uint32_t data = ta_cli_wasm_read_word(bytes), maximum = ta_cli_wasm_read_word(bytes + 4);
    uint32_t length = ta_cli_wasm_read_word(bytes + 8), growable = ta_cli_wasm_read_word(bytes + 24);
    if (named != id || !data || data % 8 || length > maximum || growable > 1) return 0;
    ta_tinyscript_shared_block block = {ta_cli_wasm_memory(host, (ta_cli_wasm_range){data, maximum}),
        maximum, length, id, growable};
    return block.data && agents_wasm_frame(&(agents_wasm_request){host, &block, frame, reply});
}

/* Wasmtime fixes this callback's signature. It never enters WASM; the runtime owns the reply area. */
static wasm_trap_t *ta_cli_wasm_service(void *environment, wasmtime_caller_t *caller,
    const wasmtime_val_t *arguments, size_t count, wasmtime_val_t *results, size_t result_count)
{
    (void)results;
    ta_cli_wasmtime *host = environment;
    if (count != 1 || result_count != 0 || arguments[0].kind != WASMTIME_I32)
        return wasmtime_trap_new("invalid host service call", sizeof "invalid host service call" - 1);
    /* Resolve the caller's memory, including during instantiation before ready is set. */
    wasmtime_extern_t memory;
    if (!wasmtime_caller_export_get(caller, "memory", 6, &memory))
        return wasmtime_trap_new("host service has no memory", sizeof "host service has no memory" - 1);
    if (memory.kind != WASMTIME_EXTERN_MEMORY) {
        wasmtime_extern_delete(&memory);
        return wasmtime_trap_new("host service has invalid memory", sizeof "host service has invalid memory" - 1);
    }
    host->memory = memory.of.memory;
    wasmtime_extern_delete(&memory);
    uint32_t offset = (uint32_t)arguments[0].of.i32;
    uint8_t *record = ta_cli_wasm_memory(host, (ta_cli_wasm_range){offset, 20});
    if (!record) return wasmtime_trap_new(host->failure, strlen(host->failure));
    uint32_t input = ta_cli_wasm_read_word(record), length = ta_cli_wasm_read_word(record + 4);
    uint32_t output = ta_cli_wasm_read_word(record + 8), capacity = ta_cli_wasm_read_word(record + 12);
    uint8_t *frame = ta_cli_wasm_memory(host, (ta_cli_wasm_range){input, length});
    uint8_t *reply = ta_cli_wasm_memory(host, (ta_cli_wasm_range){output, capacity});
    ta_tinyscript_buffer buffer = {reply, capacity, 0};
    ta_wire_frame parsed;
    int atomics = length && frame && ta_wire_read_frame((ta_bytes){frame, length}, &parsed) &&
        parsed.method.length > 8 && ta_equal((ta_bytes){parsed.method.data, 8}, ta_text("atomics."));
    /* A top-level await keeps its engine call live. An empty input asks for one asynchronous
     * reply using the same non-reentrant next callback as the between-export drain. */
    int answered = length ? (frame && reply ? (atomics ? ta_cli_wasm_atomics(host, &parsed, &buffer) :
        host->request->service(host->request->context, (ta_tinyscript_bytes){frame, length}, &buffer)) : 0) :
        (reply && host->request->next ? host->request->next(host->request->context, host, &buffer) : 0);
    if (!reply || answered < 0 || (length && !answered) || buffer.length > capacity) {
        ta_cli_wasm_fail(host, "host service failed or reply exceeded its capacity");
        return wasmtime_trap_new(host->failure, strlen(host->failure));
    }
    ta_cli_wasm_write_word(record + 16, (uint32_t)buffer.length);
    return NULL;
}

static int ta_cli_wasm_copy(ta_cli_wasmtime *host, ta_tinyscript_bytes bytes, uint32_t *offset)
{
    if (bytes.length > UINT32_MAX) return ta_cli_wasm_fail(host, "input exceeds WebAssembly's address space");
    wasmtime_val_t argument = ta_cli_wasm_i32((uint32_t)bytes.length), result;
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_allocate",
            .arguments = &argument, .count = 1, .result = &result})) return 0;
    if (result.kind != WASMTIME_I32) return ta_cli_wasm_fail(host, "invalid runtime allocation result");
    *offset = (uint32_t)result.of.i32;
    if (!*offset && bytes.length) return ta_cli_wasm_fail(host, "runtime allocation failed");
    uint8_t *destination = ta_cli_wasm_memory(host, (ta_cli_wasm_range){*offset, bytes.length});
    if (!destination) return 0;
    if (bytes.length) memcpy(destination, bytes.data, bytes.length);
    return 1;
}

static int ta_cli_wasm_status(ta_cli_wasmtime *host, const ta_cli_wasm_call_request *call)
{
    wasmtime_val_t result;
    ta_cli_wasm_call_request checked = *call;
    checked.result = &result;
    if (!ta_cli_wasm_call(host, &checked)) return 0;
    if (result.kind != WASMTIME_I32) {
        wasmtime_val_unroot(&result);
        return ta_cli_wasm_fail(host, "expected an i32 runtime status");
    }
    host->status = (uint32_t)result.of.i32;
    if (host->status != TA_TINYSCRIPT_OK)
        return ta_cli_wasm_fail(host, call->name);
    return 1;
}

typedef struct { const char *slot, *function; int optional; } ta_cli_wasm_binding;

static int ta_cli_wasm_bind(ta_cli_wasmtime *host, const ta_cli_wasm_binding *binding)
{
    wasmtime_extern_t function, table;
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.instance = &host->program, .name = binding->function}, &function))
        return binding->optional ? 1 : ta_cli_wasm_fail(host, binding->function);
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.name = "__indirect_function_table"}, &table)) {
        wasmtime_extern_delete(&function);
        return ta_cli_wasm_fail(host, "runtime function table is missing");
    }
    uint32_t slot;
    int good = function.kind == WASMTIME_EXTERN_FUNC && table.kind == WASMTIME_EXTERN_TABLE &&
        ta_cli_wasm_number(host, binding->slot, &slot);
    if (good) {
        wasmtime_val_t value = {.kind = WASMTIME_FUNCREF, .of.funcref = function.of.func};
        host->error = wasmtime_table_set(host->context, &table.of.table, slot, &value);
        good = host->error == NULL;
    }
    wasmtime_extern_delete(&table);
    wasmtime_extern_delete(&function);
    return good ? 1 : ta_cli_wasm_fail(host, "could not bind the compiled module's function table");
}

static int ta_cli_wasm_leb(ta_tinyscript_bytes *bytes, uint32_t *value)
{
    *value = 0;
    for (unsigned shift = 0; shift < 35 && bytes->length; shift += 7) {
        uint8_t byte = *bytes->data++;
        --bytes->length;
        if (shift == 28 && (byte & 0xf0)) return 0;
        *value |= (uint32_t)(byte & 127) << shift;
        if (!(byte & 128)) return 1;
    }
    return 0;
}

typedef struct {
    uint32_t slot;
    bool present;
} ta_cli_wasm_continuation;

/* Read continuation metadata from split WASM or merged TSM declarations, never compile TSM. */
static int ta_cli_wasm_read_continuation(ta_cli_wasmtime *host, ta_cli_wasm_continuation *continuation)
{
    *continuation = (ta_cli_wasm_continuation){0};
    ta_tinyscript_bytes bytes = host->request->module;
    static const uint8_t wasm_header[8] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    static const uint8_t metadata_header[8] = {'T', 'S', 'M', 0, 1, 0, 0, 0};
    const uint8_t *header = host->request->merged ? metadata_header : wasm_header;
    if (bytes.length < 8 || memcmp(bytes.data, header, 8) != 0)
        return ta_cli_wasm_fail(host, "invalid module or metadata header");
    bytes.data += 8;
    bytes.length -= 8;
    while (bytes.length) {
        uint8_t kind = *bytes.data++;
        --bytes.length;
        uint32_t length;
        if (!ta_cli_wasm_leb(&bytes, &length) || length > bytes.length)
            return ta_cli_wasm_fail(host, "malformed WebAssembly section");
        ta_tinyscript_bytes section = {bytes.data, length};
        bytes.data += length;
        bytes.length -= length;
        if (host->request->merged && kind == 10)
            return ta_cli_wasm_fail(host, "tinyscript.metadata contains executable code");
        if (kind != 0) continue;
        uint32_t name;
        if (!ta_cli_wasm_leb(&section, &name) || name > section.length)
            return ta_cli_wasm_fail(host, "malformed custom section");
        static const char wanted[] = "tinyscript.continuations";
        if (name != sizeof wanted - 1 || memcmp(section.data, wanted, name) != 0) continue;
        section.data += name;
        section.length -= name;
        if (!section.length || *section.data != 3)
            return ta_cli_wasm_fail(host, "incompatible tinyscript.continuations version: expected 3; recompile the program");
        ++section.data;
        --section.length;
        if (continuation->present) return ta_cli_wasm_fail(host, "duplicate continuation metadata");
        if (!ta_cli_wasm_leb(&section, &continuation->slot)) return ta_cli_wasm_fail(host, "missing continuation table slot");
        continuation->present = true;
    }
    return 1;
}

static int ta_cli_wasm_bind_continuation(ta_cli_wasmtime *host, const ta_cli_wasm_continuation *continuation)
{
    if (!continuation->present) return 1;
    wasmtime_extern_t table, function;
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.instance = &host->program, .name = "tinyscript.table"}, &table))
        return ta_cli_wasm_fail(host, "compiled module's table is missing");
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.name = "continuation"}, &function)) {
        wasmtime_extern_delete(&table);
        return ta_cli_wasm_fail(host, "runtime continuation export is missing");
    }
    int good = table.kind == WASMTIME_EXTERN_TABLE && function.kind == WASMTIME_EXTERN_FUNC;
    if (good) {
        wasmtime_val_t value = {.kind = WASMTIME_FUNCREF, .of.funcref = function.of.func};
        host->error = wasmtime_table_set(host->context, &table.of.table, continuation->slot, &value);
        good = host->error == NULL;
    }
    wasmtime_extern_delete(&function);
    wasmtime_extern_delete(&table);
    return good ? 1 : ta_cli_wasm_fail(host, "could not bind compiled continuations");
}

/* Link failures are synchronous refusals, not fatal host errors: the runtime turns the refusal
 * into a guest exception. Do not leave a pending Wasmtime exception on the re-entrant store. */
static void ta_cli_wasm_discard_failure(ta_cli_wasmtime *host)
{
    if (host->error) wasmtime_error_delete(host->error);
    if (host->trap) wasm_trap_delete(host->trap);
    wasmtime_exnref_t exception;
    if (wasmtime_context_take_exception(host->context, &exception)) wasmtime_exnref_unroot(&exception);
}

typedef struct {
    const wasmtime_module_t *module;
    int trusted;
} ta_cli_wasm_import_request;

/* Only the runtime's own built-ins may resolve public intrinsic names to their private drivers.
 * Ordinary modules never receive private exports, including when they explicitly request one. */
static int ta_cli_wasm_imports(ta_cli_wasmtime *host, wasmtime_linker_t *linker, const ta_cli_wasm_import_request *request)
{
    static const char prefix[] = "tinyscript.private.";
    wasm_importtype_vec_t imports;
    wasmtime_module_imports(request->module, &imports);
    int good = 1;
    for (size_t index = 0; good && index < imports.size; ++index) {
        const wasm_name_t *space = wasm_importtype_module(imports.data[index]);
        const wasm_name_t *name = wasm_importtype_name(imports.data[index]);
        if (space->size != 10 || memcmp(space->data, "tinyscript", 10) != 0 ||
            (name->size >= sizeof prefix - 1 && memcmp(name->data, prefix, sizeof prefix - 1) == 0)) {
            good = ta_cli_wasm_fail(host, "program imports an unavailable WebAssembly runtime capability");
            break;
        }
        wasmtime_extern_t item;
        int found = 0;
        if (request->trusted) {
            if (name->size > SIZE_MAX - (sizeof prefix - 1)) {
                good = ta_cli_wasm_fail(host, "built-in import name is too large");
                break;
            }
            size_t length = sizeof prefix - 1 + name->size;
            char *alias = malloc(length);
            if (!alias) { good = ta_cli_wasm_fail(host, "could not allocate built-in import name"); break; }
            memcpy(alias, prefix, sizeof prefix - 1);
            memcpy(alias + sizeof prefix - 1, name->data, name->size);
            found = wasmtime_instance_export_get(host->context, &host->runtime, alias, length, &item);
            free(alias);
        }
        if (!found) found = wasmtime_instance_export_get(host->context, &host->runtime, name->data, name->size, &item);
        if (!found) { good = ta_cli_wasm_fail(host, "WebAssembly runtime import is missing"); break; }
        wasmtime_extern_t previous;
        if (wasmtime_linker_get(linker, host->context, space->data, space->size, name->data, name->size, &previous))
            wasmtime_extern_delete(&previous);
        else host->error = wasmtime_linker_define(linker, host->context, space->data, space->size, name->data, name->size, &item);
        wasmtime_extern_delete(&item);
        good = host->error == NULL;
    }
    wasm_importtype_vec_delete(&imports);
    return good;
}

static int ta_cli_wasm_link_instance(ta_cli_wasmtime *host, const uint32_t *fields)
{
    ta_cli_wasm_linked **at = &host->linked;
    while (*at && (*at)->identity != fields[2]) at = &(*at)->next;
    if (!fields[1]) {
        if (*at) {
            ta_cli_wasm_linked *previous = *at;
            *at = previous->next;
            free(previous);
        }
        return 1;
    }
    if (*at) return 0; /* Never replace a live identity. */
    uint8_t *source = ta_cli_wasm_memory(host, (ta_cli_wasm_range){fields[0], fields[1]});
    if (!source) return 0;
    /* Instantiation/globals may grow memory. Keep metadata outside the guest until binding ends. */
    uint8_t *bytes = malloc(fields[1]);
    ta_cli_wasm_linked *linked = malloc(sizeof *linked);
    if (!bytes || !linked) { free(bytes); free(linked); return 0; }
    memcpy(bytes, source, fields[1]);
    ta_cli_wasmtime nested = *host;
    nested.error = NULL;
    nested.trap = NULL;
    nested.failure = NULL;
    ta_cli_wasmtime_request request = *host->request;
    request.module = (ta_tinyscript_bytes){bytes, fields[1]};
    request.merged = 0;
    nested.request = &request;
    wasmtime_module_t *module = NULL;
    wasmtime_linker_t *linker = wasmtime_linker_new(host->engine);
    ta_cli_wasm_continuation continuation;
    int good = linker != NULL && ta_cli_wasm_read_continuation(&nested, &continuation);
    if (good) {
        nested.error = wasmtime_module_new(host->engine, bytes, fields[1], &module);
        good = nested.error == NULL;
    }
    if (good) good = ta_cli_wasm_imports(&nested, linker, &(ta_cli_wasm_import_request){.module = module});
    if (good) {
        nested.error = wasmtime_linker_instantiate(linker, host->context, module, &nested.program, &nested.trap);
        good = !nested.error && !nested.trap && !wasmtime_context_has_exception(host->context);
        if (nested.error) {
            /* The callback must return a refusal so the runtime can discard the unpublished
             * link. Do not discard Wasmtime's reason with its temporary error, notably the
             * cumulative instance ceiling: unlink cannot return that capacity to the store. */
            wasm_name_t detail;
            wasmtime_error_message(nested.error, &detail);
            fflush(stdout);
            fputs("tinyscript: dynamic WebAssembly instantiation refused: ", stderr);
            fwrite(detail.data, 1, detail.size, stderr);
            fputc('\n', stderr);
            wasm_byte_vec_delete(&detail);
        }
    }
    if (good) {
        wasmtime_val_t globals = ta_cli_wasm_i32(fields[3]);
        good = ta_cli_wasm_call(&nested, &(ta_cli_wasm_call_request){.instance = &nested.program,
            .name = "tinyscript.globals", .arguments = &globals, .count = 1}) && ta_cli_wasm_bind_continuation(&nested, &continuation);
    }
    if (good) {
        *linked = (ta_cli_wasm_linked){host->linked, fields[2], nested.program};
        host->linked = linked;
    } else free(linked);
    if (module) wasmtime_module_delete(module);
    if (linker) wasmtime_linker_delete(linker);
    free(bytes);
    ta_cli_wasm_discard_failure(&nested);
    return good;
}

static wasm_trap_t *ta_cli_wasm_link(void *environment, wasmtime_caller_t *caller,
    const wasmtime_val_t *arguments, size_t count, wasmtime_val_t *results, size_t result_count)
{
    (void)caller;
    ta_cli_wasmtime *host = environment;
    if (count != 1 || result_count != 1 || arguments[0].kind != WASMTIME_I32)
        return wasmtime_trap_new("invalid dynamic link call", sizeof "invalid dynamic link call" - 1);
    uint8_t *record = ta_cli_wasm_memory(host, (ta_cli_wasm_range){(uint32_t)arguments[0].of.i32, 16});
    if (!record) return wasmtime_trap_new(host->failure, strlen(host->failure));
    uint32_t fields[4];
    for (size_t index = 0; index < 4; ++index) fields[index] = ta_cli_wasm_read_word(record + index * 4);
    results[0] = ta_cli_wasm_i32((uint32_t)ta_cli_wasm_link_instance(host, fields));
    return NULL;
}

/* Give a guest exception back through the runtime's value window. Other exceptions remain pending
 * and propagate as engine failures, rather than being mistaken for the runtime's i64 tag. */
static int ta_cli_wasm_catch(ta_cli_wasmtime *host, uint32_t window)
{
    wasmtime_exnref_t exception;
    if (!wasmtime_context_take_exception(host->context, &exception)) return 0;
    wasmtime_extern_t expected;
    int caught = 0;
    if (ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.name = "exception"}, &expected)) {
        wasmtime_tag_t tag;
        wasmtime_error_t *error = wasmtime_exnref_tag(host->context, &exception, &tag);
        if (!error && expected.kind == WASMTIME_EXTERN_TAG && wasmtime_tag_eq(host->context, &tag, &expected.of.tag)) {
            wasmtime_val_t value;
            error = wasmtime_exnref_field(host->context, &exception, 0, &value);
            if (!error) {
                uint8_t *destination = ta_cli_wasm_memory(host, (ta_cli_wasm_range){window, 8});
                if (value.kind == WASMTIME_I64 && destination) {
                    uint64_t bits = (uint64_t)value.of.i64;
                    for (uint32_t index = 0; index < 8; ++index) destination[index] = (uint8_t)(bits >> (index * 8));
                    caught = 1;
                }
                wasmtime_val_unroot(&value);
            }
        }
        if (error) wasmtime_error_delete(error);
        wasmtime_extern_delete(&expected);
    }
    if (!caught) {
        if (host->trap) wasm_trap_delete(host->trap);
        host->trap = wasmtime_context_set_exception(host->context, &exception);
    }
    wasmtime_exnref_unroot(&exception);
    return caught;
}

static wasm_trap_t *ta_cli_wasm_callback_failure(ta_cli_wasmtime *host)
{
    if (host->error) {
        wasm_name_t message;
        wasmtime_error_message(host->error, &message);
        wasm_trap_t *trap = wasmtime_trap_new(message.data, message.size);
        wasm_byte_vec_delete(&message);
        wasmtime_error_delete(host->error);
        if (host->trap) wasm_trap_delete(host->trap);
        return trap;
    }
    if (host->trap) return host->trap;
    const char *failure = host->failure ? host->failure : "dynamic WebAssembly execution failed";
    return wasmtime_trap_new(failure, strlen(failure));
}

static wasm_trap_t *ta_cli_wasm_execute(void *environment, wasmtime_caller_t *caller,
    const wasmtime_val_t *arguments, size_t count, wasmtime_val_t *results, size_t result_count)
{
    (void)caller;
    ta_cli_wasmtime *host = environment;
    if (count != 1 || result_count != 1 || arguments[0].kind != WASMTIME_I32)
        return wasmtime_trap_new("invalid dynamic execute call", sizeof "invalid dynamic execute call" - 1);
    uint8_t *record = ta_cli_wasm_memory(host, (ta_cli_wasm_range){(uint32_t)arguments[0].of.i32, 16});
    if (!record) return wasmtime_trap_new(host->failure, strlen(host->failure));
    uint32_t fields[4];
    for (size_t index = 0; index < 4; ++index) fields[index] = ta_cli_wasm_read_word(record + index * 4);
    ta_cli_wasm_linked *linked = host->linked;
    while (linked && linked->identity != fields[0]) linked = linked->next;
    if (!linked) return wasmtime_trap_new("dynamic module identity is not linked", sizeof "dynamic module identity is not linked" - 1);
    /* The call can link/unlink another module; keep the instance handle, not a list-node pointer. */
    wasmtime_instance_t instance = linked->instance;
    ta_cli_wasmtime nested = *host;
    nested.error = NULL;
    nested.trap = NULL;
    nested.failure = NULL;
    wasmtime_val_t result = {.kind = WASMTIME_F64, .of.f64 = 0};
    int main = fields[1] == UINT32_MAX;
    int good;
    if (main) {
        wasmtime_extern_t entry;
        if (!ta_cli_wasm_export(&nested, &(ta_cli_wasm_call_request){.instance = &instance, .name = "main"}, &entry))
            return wasmtime_trap_new("dynamic module has no main", sizeof "dynamic module has no main" - 1);
        wasm_functype_t *type = entry.kind == WASMTIME_EXTERN_FUNC ? wasmtime_func_type(host->context, &entry.of.func) : NULL;
        wasmtime_extern_delete(&entry);
        if (!type) return wasmtime_trap_new("dynamic main is not a function", sizeof "dynamic main is not a function" - 1);
        size_t parameters = wasm_functype_params(type)->size, values = wasm_functype_results(type)->size;
        wasm_functype_delete(type);
        if (parameters || values > 1) return wasmtime_trap_new("invalid dynamic main signature", sizeof "invalid dynamic main signature" - 1);
        good = ta_cli_wasm_call(&nested, &(ta_cli_wasm_call_request){.instance = &instance, .name = "main",
            .result = values ? &result : NULL});
    } else {
        int resume = fields[1] == UINT32_MAX - 1;
        wasmtime_val_t input[] = {ta_cli_wasm_i32(resume ? fields[3] : fields[1]), ta_cli_wasm_i32(fields[2])};
        good = ta_cli_wasm_call(&nested, &(ta_cli_wasm_call_request){.instance = &instance,
            .name = resume ? "tinyscript.resume" : "tinyscript.call", .arguments = input, .count = 2, .result = &result});
    }
    if (!good) {
        if (ta_cli_wasm_catch(&nested, fields[2])) {
            ta_cli_wasm_discard_failure(&nested);
            results[0] = ta_cli_wasm_i32(1);
            return NULL;
        }
        return ta_cli_wasm_callback_failure(&nested);
    }
    if (!main) {
        if (result.kind != WASMTIME_I32) {
            wasmtime_val_unroot(&result);
            return wasmtime_trap_new("invalid dynamic completion status", sizeof "invalid dynamic completion status" - 1);
        }
        results[0] = result;
        return NULL;
    }
    uint64_t bits;
    if (result.kind == WASMTIME_I64) bits = (uint64_t)result.of.i64;
    else {
        double number;
        if (result.kind == WASMTIME_I32) number = (double)result.of.i32;
        else if (result.kind == WASMTIME_F32) number = (double)result.of.f32;
        else if (result.kind == WASMTIME_F64) number = result.of.f64;
        else {
            wasmtime_val_unroot(&result);
            return wasmtime_trap_new("invalid dynamic main result", sizeof "invalid dynamic main result" - 1);
        }
        memcpy(&bits, &number, sizeof bits);
    }
    uint8_t *destination = ta_cli_wasm_memory(host, (ta_cli_wasm_range){fields[2], 8});
    if (!destination) return wasmtime_trap_new(host->failure, strlen(host->failure));
    for (uint32_t index = 0; index < 8; ++index) destination[index] = (uint8_t)(bits >> (index * 8));
    results[0] = ta_cli_wasm_i32(0);
    return NULL;
}

/* This image comes from the runtime, never from a guest or a dynamic link request. Bind it before
 * opening the guest realm: runtime bind initializes the built-ins' globals through these slots. */
static int ta_cli_wasm_builtins(ta_cli_wasmtime *host)
{
    uint32_t offset, length;
    if (!ta_cli_wasm_number(host, "ta_wasm_host_builtins_image", &offset) ||
        !ta_cli_wasm_number(host, "ta_wasm_host_builtins_length", &length)) return 0;
    uint8_t *source = ta_cli_wasm_memory(host, (ta_cli_wasm_range){offset, length});
    if (!source) return 0;
    uint8_t *bytes = malloc(length);
    if (!bytes) return ta_cli_wasm_fail(host, "could not allocate compiled built-ins");
    memcpy(bytes, source, length);
    ta_cli_wasmtime trusted = *host;
    ta_cli_wasmtime_request request = *host->request;
    request.module = (ta_tinyscript_bytes){bytes, length};
    request.merged = 0;
    trusted.request = &request;
    wasmtime_module_t *module = NULL;
    wasmtime_linker_t *linker = wasmtime_linker_new(host->engine);
    ta_cli_wasm_continuation continuation;
    int good = linker != NULL;
    if (!good) ta_cli_wasm_fail(&trusted, "could not allocate built-ins linker");
    if (good) good = ta_cli_wasm_read_continuation(&trusted, &continuation);
    if (good) {
        trusted.error = wasmtime_module_new(host->engine, bytes, length, &module);
        good = trusted.error == NULL;
    }
    if (good) good = ta_cli_wasm_imports(&trusted, linker, &(ta_cli_wasm_import_request){.module = module, .trusted = 1});
    if (good) {
        trusted.error = wasmtime_linker_instantiate(linker, host->context, module, &trusted.program, &trusted.trap);
        good = !trusted.error && !trusted.trap && !wasmtime_context_has_exception(host->context);
    }
    static const ta_cli_wasm_binding bindings[] = {
        {"ta_wasm_host_builtins_globals_slot", "tinyscript.globals", 0},
        {"ta_wasm_host_builtins_resume_slot", "tinyscript.resume", 0},
    };
    for (size_t index = 0; good && index < sizeof bindings / sizeof bindings[0]; ++index)
        good = ta_cli_wasm_bind(&trusted, &bindings[index]);
    if (good) good = ta_cli_wasm_bind_continuation(&trusted, &continuation);
    if (!good) {
        host->error = trusted.error;
        host->trap = trusted.trap;
        host->failure = trusted.failure;
    }
    if (module) wasmtime_module_delete(module);
    if (linker) wasmtime_linker_delete(linker);
    free(bytes);
    return good;
}

static int ta_cli_wasm_start(ta_cli_wasmtime *host)
{
    /* Refuse an incompatible split or merged program before instantiating any guest code. */
    ta_cli_wasm_continuation continuation;
    if (!ta_cli_wasm_read_continuation(host, &continuation)) return 0;
    wasm_config_t *config = wasm_config_new();
    if (!config) return ta_cli_wasm_fail(host, "could not allocate Wasmtime configuration");
    wasmtime_config_wasm_exceptions_set(config, true);
    wasmtime_config_wasm_bulk_memory_set(config, true);
    wasmtime_config_wasm_reference_types_set(config, true);
    wasmtime_config_consume_fuel_set(config, true);
    /* TINYSCRIPT_WASMTIME_CACHE names a Wasmtime cache configuration (TOML): code compiled from the
     * runtime and the program is kept there, keyed by their bytes and the engine's settings, and
     * the next run that brings the same bytes loads it instead of compiling. Unset, nothing is kept. */
    const char *cache = getenv("TINYSCRIPT_WASMTIME_CACHE");
    if (cache && *cache) {
        host->error = wasmtime_config_cache_config_load(config, cache);
        if (host->error) {
            wasm_config_delete(config);
            return ta_cli_wasm_fail(host, "could not load the Wasmtime cache configuration TINYSCRIPT_WASMTIME_CACHE names");
        }
    }
    host->engine = wasm_engine_new_with_config(config);
    if (!host->engine) return ta_cli_wasm_fail(host, "could not open Wasmtime engine");
    host->store = wasmtime_store_new(host->engine, NULL, NULL);
    if (!host->store) return ta_cli_wasm_fail(host, "could not open Wasmtime store");
    host->context = wasmtime_store_context(host->store);
    size_t cap = host->request->max_memory;
    wasmtime_store_limiter(host->store, cap ? (cap > (uint64_t)INT64_MAX ? INT64_MAX : (int64_t)cap) : -1,
        -1, TA_CLI_WASM_INSTANCE_LIMIT, -1, -1);
    host->error = wasmtime_context_set_fuel(host->context, host->request->fuel);
    if (host->error) return ta_cli_wasm_fail(host, "could not set Wasmtime fuel");
    host->linker = wasmtime_linker_new(host->engine);
    if (!host->linker) return ta_cli_wasm_fail(host, "could not open Wasmtime linker");
    wasm_valtype_t *parameter = wasm_valtype_new_i32();
    if (!parameter) return ta_cli_wasm_fail(host, "could not allocate service parameter type");
    wasm_valtype_vec_t parameters, results;
    wasm_valtype_vec_new(&parameters, 1, &parameter);
    wasm_valtype_vec_new_empty(&results);
    wasm_functype_t *type = wasm_functype_new(&parameters, &results);
    if (!type) return ta_cli_wasm_fail(host, "could not allocate service function type");
    host->error = wasmtime_linker_define_func(host->linker, "tinyscript_host", 15, "service", 7,
        type, ta_cli_wasm_service, host, NULL);
    wasm_functype_delete(type);
    if (host->error) return ta_cli_wasm_fail(host, "could not define host services");
    type = wasm_functype_new_1_1(wasm_valtype_new_i32(), wasm_valtype_new_i32());
    if (!type) return ta_cli_wasm_fail(host, "could not allocate dynamic callback type");
    host->error = wasmtime_linker_define_func(host->linker, "tinyscript_host", 15, "link", 4,
        type, ta_cli_wasm_link, host, NULL);
    if (!host->error) host->error = wasmtime_linker_define_func(host->linker, "tinyscript_host", 15, "execute", 7,
        type, ta_cli_wasm_execute, host, NULL);
    wasm_functype_delete(type);
    if (host->error) return ta_cli_wasm_fail(host, "could not define dynamic WebAssembly callbacks");
    host->error = wasmtime_module_new(host->engine, host->request->runtime.data, host->request->runtime.length, &host->runtime_module);
    if (host->error) return ta_cli_wasm_fail(host, "could not compile WebAssembly runtime");
    host->error = wasmtime_linker_instantiate(host->linker, host->context, host->runtime_module, &host->runtime, &host->trap);
    if (host->error || host->trap) return ta_cli_wasm_fail(host, "could not instantiate WebAssembly runtime");
    wasmtime_extern_t memory;
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.name = "memory"}, &memory))
        return ta_cli_wasm_fail(host, "runtime memory export is missing");
    int good = memory.kind == WASMTIME_EXTERN_MEMORY;
    if (good) host->memory = memory.of.memory;
    wasmtime_extern_delete(&memory);
    if (!good) return ta_cli_wasm_fail(host, "runtime memory export has the wrong type");
    host->ready = 1;
    if (!ta_cli_wasm_builtins(host)) return 0;
    uint32_t offset;
    if (!ta_cli_wasm_copy(host, host->request->module, &offset)) return 0;
    wasmtime_val_t arguments[] = {ta_cli_wasm_i32(offset), ta_cli_wasm_i32((uint32_t)host->request->module.length)};
    if (!ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_open", .arguments = arguments, .count = 2})) return 0;
    if (host->request->merged) host->program = host->runtime;
    else {
        host->error = wasmtime_module_new(host->engine, host->request->module.data, host->request->module.length, &host->program_module);
        if (host->error) return ta_cli_wasm_fail(host, "could not compile WebAssembly program");
        if (!ta_cli_wasm_imports(host, host->linker, &(ta_cli_wasm_import_request){.module = host->program_module})) return 0;
        host->error = wasmtime_linker_instantiate(host->linker, host->context, host->program_module, &host->program, &host->trap);
        if (host->error || host->trap) return ta_cli_wasm_fail(host, "could not instantiate WebAssembly program");
    }
    static const ta_cli_wasm_binding bindings[] = {
        {"ta_wasm_host_globals_slot", "tinyscript.globals", 0},
        {"ta_wasm_host_call_slot", "tinyscript.call", 1},
        {"ta_wasm_host_resume_slot", "tinyscript.resume", 0},
    };
    for (size_t index = 0; index < sizeof bindings / sizeof bindings[0]; ++index)
        if (!ta_cli_wasm_bind(host, &bindings[index])) return 0;
    return ta_cli_wasm_bind_continuation(host, &continuation) &&
        ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_bind"});
}

static int ta_cli_wasm_result_bytes(ta_cli_wasmtime *host, ta_tinyscript_bytes *bytes)
{
    uint32_t offset, length;
    if (!ta_cli_wasm_number(host, "ta_wasm_host_result_bytes", &offset) ||
        !ta_cli_wasm_number(host, "ta_wasm_host_result_length", &length)) return 0;
    uint8_t *data = ta_cli_wasm_memory(host, (ta_cli_wasm_range){offset, length});
    *bytes = (ta_tinyscript_bytes){data, length};
    return data != NULL;
}

static int ta_cli_wasm_drain(ta_cli_wasmtime *host)
{
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_drain"})) return 0;
    /* Scalar replies: an id and undefined (timer), or "ok"/"timed-out" (waitAsync). */
    uint8_t storage[32];
    for (;;) {
        ta_tinyscript_buffer reply = {storage, sizeof storage, 0};
        int next = host->request->next ? host->request->next(host->request->context, host, &reply) : 0;
        if (!next) return 1;
        if (next < 0 || reply.length > reply.capacity) return ta_cli_wasm_fail(host, "asynchronous host reply failed");
        uint32_t offset;
        if (!ta_cli_wasm_copy(host, (ta_tinyscript_bytes){reply.data, reply.length}, &offset)) return 0;
        wasmtime_val_t arguments[] = {ta_cli_wasm_i32(offset), ta_cli_wasm_i32((uint32_t)reply.length)};
        if (!ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_reply", .arguments = arguments, .count = 2}) ||
            !ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_drain"})) return 0;
    }
}

static int ta_cli_wasm_describe(ta_cli_wasmtime *host, const wasmtime_val_t *bits)
{
    if (bits->kind != WASMTIME_I64 || !ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){
            .name = "ta_wasm_host_describe", .arguments = bits, .count = 1})) return 0;
    ta_tinyscript_bytes bytes;
    if (!ta_cli_wasm_result_bytes(host, &bytes)) return 0;
    ta_tinyscript_cbor_item item;
    ta_tinyscript_cbor_document document = {bytes, &item, 1, 0};
    if (ta_tinyscript_cbor_decode(&document) != TA_TINYSCRIPT_OK || item.kind != TA_TINYSCRIPT_CBOR_TEXT) return 0;
    fflush(stdout);
    fputs("tinyscript: uncaught exception: ", stderr);
    fwrite(item.bytes.data, 1, item.bytes.length, stderr);
    fputc('\n', stderr);
    host->reported = 1;
    return 1;
}

static int ta_cli_wasm_run_export(ta_cli_wasmtime *host, const char *name, int print)
{
    wasmtime_extern_t item;
    if (!ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.instance = &host->program, .name = name}, &item))
        return host->request->global_export && strcmp(name, host->request->global_export) == 0 ?
            ta_cli_wasm_fail(host, "global factory export was not found") : 1;
    if (item.kind != WASMTIME_EXTERN_FUNC) {
        wasmtime_extern_delete(&item);
        return ta_cli_wasm_fail(host, "program export is not a function");
    }
    wasm_functype_t *type = wasmtime_func_type(host->context, &item.of.func);
    wasmtime_extern_delete(&item);
    if (!type) return ta_cli_wasm_fail(host, "could not read export signature");
    size_t parameters = wasm_functype_params(type)->size, results = wasm_functype_results(type)->size;
    wasm_valkind_t kind = results == 1 ? wasm_valtype_kind(wasm_functype_results(type)->data[0]) : WASM_I32;
    wasm_valkind_t parameter = parameters == 1 ? wasm_valtype_kind(wasm_functype_params(type)->data[0]) : WASM_I32;
    wasm_functype_delete(type);
    if (parameters > 1 || (parameters && (strcmp(name, "main") != 0 ||
            (parameter != WASM_I32 && parameter != WASM_I64 && parameter != WASM_F64))) ||
            results > 1 || (results && kind != WASM_I32 && kind != WASM_I64 && kind != WASM_F32 && kind != WASM_F64))
        return ta_cli_wasm_fail(host, "the CLI requires main to accept no parameters or one arguments array, and return a scalar");
    wasmtime_val_t argument;
    if (parameters) {
        wasmtime_val_t packed = ta_cli_wasm_i32(parameter == WASM_I64), lane;
        if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_argument",
                .arguments = &packed, .count = 1, .result = &lane})) return 0;
        if (lane.kind != WASMTIME_I64) return ta_cli_wasm_fail(host, "invalid arguments carrier");
        if (parameter == WASM_I64) argument = lane;
        else {
            double scalar;
            memcpy(&scalar, &lane.of.i64, sizeof scalar);
            argument = parameter == WASM_I32 ? ta_cli_wasm_i32((uint32_t)(int32_t)scalar) :
                (wasmtime_val_t){.kind = WASMTIME_F64, .of.f64 = scalar};
        }
    }
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_enter"})) return 0;
    wasmtime_val_t result;
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.instance = &host->program, .name = name,
            .arguments = parameters ? &argument : NULL, .count = parameters,
            .result = results ? &result : NULL})) return 0;
    wasmtime_val_t bits;
    if (results) {
        if (result.kind == WASMTIME_I64) bits = result;
        else {
            uint32_t offset;
            ta_tinyscript_bytes encoded = {(const uint8_t *)name, strlen(name)};
            if (!ta_cli_wasm_copy(host, encoded, &offset)) return 0;
            wasmtime_val_t arguments[] = {ta_cli_wasm_i32(offset), ta_cli_wasm_i32((uint32_t)encoded.length)}, result_type;
            if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_export_result",
                    .arguments = arguments, .count = 2, .result = &result_type})) return 0;
            double number = result.kind == WASMTIME_I32 ? (double)result.of.i32 :
                result.kind == WASMTIME_F32 ? (double)result.of.f32 : result.of.f64;
            wasmtime_val_t box[] = {result_type, {.kind = WASMTIME_F64, .of.f64 = number}};
            if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_box", .arguments = box, .count = 2, .result = &bits})) return 0;
        }
        if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_keep", .arguments = &bits, .count = 1})) return 0;
    }
    if (!ta_cli_wasm_drain(host)) return 0;
    if (!results || !print) return 1;
    wasmtime_val_t settled;
    if (!ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_settled", .arguments = &bits, .count = 1, .result = &settled})) return 0;
    if (settled.kind != WASMTIME_I32) {
        wasmtime_val_unroot(&settled);
        return ta_cli_wasm_fail(host, "expected an i32 promise settlement");
    }
    if (settled.of.i32 == TA_TINYSCRIPT_PROMISE_PENDING) return ta_cli_wasm_fail(host, "main's promise is still pending");
    if (settled.of.i32 == TA_TINYSCRIPT_PROMISE_REJECTED) {
        if (ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_settled_value", .result = &bits}))
            ta_cli_wasm_describe(host, &bits);
        return ta_cli_wasm_fail(host, "main's promise was rejected");
    }
    if (settled.of.i32 == TA_TINYSCRIPT_PROMISE_FULFILLED &&
        !ta_cli_wasm_call(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_settled_value", .result = &bits})) return 0;
    if (!ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_result", .arguments = &bits, .count = 1})) return 0;
    ta_tinyscript_bytes bytes;
    return ta_cli_wasm_result_bytes(host, &bytes) && host->request->result(host->request->context, bytes);
}

/* A pending WASM exception is taken before any more calls; otherwise the store cannot be reused
 * to ask the runtime for its diagnostic. Only the runtime's own i64 exception tag is unboxed. */
static void ta_cli_wasm_report(ta_cli_wasmtime *host)
{
    wasmtime_error_t *error = host->error;
    wasm_trap_t *trap = host->trap;
    const char *failure = host->failure;
    host->error = NULL;
    host->trap = NULL;
    host->failure = NULL;
    int described = 0;
    wasmtime_exnref_t exception;
    if (host->context && wasmtime_context_take_exception(host->context, &exception)) {
        wasmtime_extern_t expected;
        if (host->ready && ta_cli_wasm_export(host, &(ta_cli_wasm_call_request){.name = "exception"}, &expected)) {
            wasmtime_tag_t tag;
            wasmtime_error_t *query = wasmtime_exnref_tag(host->context, &exception, &tag);
            if (!query && expected.kind == WASMTIME_EXTERN_TAG && wasmtime_tag_eq(host->context, &expected.of.tag, &tag)) {
                wasmtime_val_t bits;
                query = wasmtime_exnref_field(host->context, &exception, 0, &bits);
                if (!query) {
                    described = ta_cli_wasm_describe(host, &bits);
                    wasmtime_val_unroot(&bits);
                }
            }
            if (query) wasmtime_error_delete(query);
            wasmtime_extern_delete(&expected);
        }
        wasmtime_exnref_unroot(&exception);
    }
    if (!described) {
        wasm_name_t detail;
        fflush(stdout);
        fputs("tinyscript: ", stderr);
        wasmtime_trap_code_t code;
        if (trap && wasmtime_trap_code(trap, &code) && code == WASMTIME_TRAP_CODE_OUT_OF_FUEL)
            fputs("instruction budget exhausted", stderr);
        else if (error || trap) {
            if (error) wasmtime_error_message(error, &detail);
            else wasm_trap_message(trap, &detail);
            size_t length = detail.size;
            if (length && detail.data[length - 1] == '\0') --length;
            fwrite(detail.data, 1, length, stderr);
            wasm_byte_vec_delete(&detail);
        } else {
            fputs(failure ? failure : "WebAssembly execution failed", stderr);
            if (host->status) fprintf(stderr, " (status %u)", host->status);
        }
        if (host->ready && !host->failure) {
            uint32_t status, offset, length;
            if (ta_cli_wasm_number(host, "ta_wasm_host_status", &status) && status != TA_TINYSCRIPT_OK) {
                fprintf(stderr, " [runtime status %u]", status);
                if (ta_cli_wasm_number(host, "ta_wasm_host_reason_length", &length) && length &&
                    ta_cli_wasm_number(host, "ta_wasm_host_reason", &offset)) {
                    uint8_t *reason = ta_cli_wasm_memory(host, (ta_cli_wasm_range){offset, length});
                    if (reason) { fputs(": ", stderr); fwrite(reason, 1, length, stderr); }
                }
            }
        }
        fputc('\n', stderr);
    }
    if (error) wasmtime_error_delete(error);
    if (trap) wasm_trap_delete(trap);
}

static int ta_cli_wasm_write_slot(ta_cli_wasmtime *host, uint32_t slot, ta_tinyscript_bytes bytes)
{
    uint32_t offset;
    if (!ta_cli_wasm_copy(host, bytes, &offset)) return 0;
    wasmtime_val_t arguments[] = {ta_cli_wasm_i32(slot), ta_cli_wasm_i32(offset), ta_cli_wasm_i32((uint32_t)bytes.length)};
    return ta_cli_wasm_status(host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_write_slot",
        .arguments = arguments, .count = 3});
}

int ta_cli_wasmtime_run(const ta_cli_wasmtime_request *request)
{
    ta_cli_wasmtime host = {.request = request};
    int good = ta_cli_wasm_start(&host) && ta_cli_wasm_write_slot(&host, 2, request->arguments) &&
        ta_cli_wasm_run_export(&host, "tinyscript.start", 0);
    if (good && request->global_export)
        good = ta_cli_wasm_run_export(&host, request->global_export, 0) &&
            ta_cli_wasm_write_slot(&host, 1, request->global_name) &&
            ta_cli_wasm_status(&host, &(ta_cli_wasm_call_request){.name = "ta_wasm_host_bind_global"});
    if (good) good = ta_cli_wasm_run_export(&host, "main", 1);
    if (!good && !host.reported) ta_cli_wasm_report(&host);
    agents_wasm_close(&host);
    if (host.error) wasmtime_error_delete(host.error);
    if (host.trap) wasm_trap_delete(host.trap);
    if (host.program_module) wasmtime_module_delete(host.program_module);
    if (host.runtime_module) wasmtime_module_delete(host.runtime_module);
    if (host.linker) wasmtime_linker_delete(host.linker);
    while (host.linked) {
        ta_cli_wasm_linked *next = host.linked->next;
        free(host.linked);
        host.linked = next;
    }
    if (host.store) wasmtime_store_delete(host.store);
    if (host.engine) wasm_engine_delete(host.engine);
    return good ? 0 : 1;
}
