/*
 * Freestanding WebAssembly bridge for the tinyscript playground.
 *
 * Linked with tinyscript's library objects and tinyparse for
 * wasm32-freestanding with zero imports. Memory above __heap_base is managed
 * by a power-of-two bump and free-list allocator matching tinyactors-core's
 * allocator_wasm.c; every exported function takes at most three parameters.
 */
#include "tinyscript.h"

enum {
    WASM_PAGE = 65536u,
    MIN_SHIFT = 4u,
    CLASSES = 27u,
    COMPILE_SCRATCH_BYTES = 16u * 1024u * 1024u,
    IMAGE_BYTES = 4u * 1024u * 1024u,
    MODULE_BYTES = 8u * 1024u * 1024u,
    EXECUTOR_BYTES = 2u * 1024u * 1024u,
    COMPILE_CACHE_BYTES = 4u * 1024u * 1024u,
    HOST_BUFFER_BYTES = 64u * 1024u,
    REALM_LIMIT_BYTES = 64u * 1024u * 1024u,
    RESULT_BYTES = 512u * 1024u,
    SCRATCH_BYTES = 512u * 1024u,
    MAX_FIXTURE_FILES = 32u,
    MODE_PLAYGROUND = 0u,
    MODE_SCRIPT = 1u,
    MODE_MODULE = 2u,
    OUTPUT_NONE = 0u,
    OUTPUT_CBOR = 1u,
    OUTPUT_TEXT = 2u,
    OUTPUT_WASM = 3u
};

extern unsigned char __heap_base;

static uintptr_t heap_next;
static uintptr_t heap_limit;
static void *free_lists[CLASSES];

static unsigned size_class(size_t size, size_t alignment)
{
    if (alignment > WASM_PAGE || (alignment & (alignment - 1u)) != 0u) return CLASSES;
    size_t need = size > alignment ? size : alignment;
    unsigned shift = MIN_SHIFT;
    while (shift < MIN_SHIFT + CLASSES && ((size_t)1u << shift) < need) shift++;
    return shift - MIN_SHIFT;
}

static size_t class_size(unsigned index) { return (size_t)1u << (index + MIN_SHIFT); }

static void *carve(unsigned index)
{
    size_t size = class_size(index);
    size_t align = size < WASM_PAGE ? size : WASM_PAGE;
    if (heap_next == 0u) {
        heap_next = (uintptr_t)&__heap_base;
        heap_limit = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE;
    }
    uintptr_t start = (heap_next + (align - 1u)) & ~(uintptr_t)(align - 1u);
    uintptr_t end = start + size;
    if (end < start) return NULL;
    if (end > heap_limit) {
        /* Another subsystem (typescript-vm.c) may also call memory.grow;
         * never claim pages grown past our own heap_limit. */
        size_t pages = (size + WASM_PAGE - 1u) / WASM_PAGE;
        size_t old_pages = __builtin_wasm_memory_grow(0, pages);
        if (old_pages == (size_t)-1) return NULL;
        start = (uintptr_t)old_pages * WASM_PAGE;
        end = start + size;
        if (end < start) return NULL;
        heap_limit = start + pages * WASM_PAGE;
    }
    heap_next = end;
    return (void *)start;
}

void *wasm_alloc(size_t size, size_t alignment)
{
    if (alignment == 0u) alignment = 1u;
    unsigned index = size_class(size, alignment);
    if (index >= CLASSES) return NULL;
    void *block = free_lists[index];
    if (block != NULL) {
        free_lists[index] = *(void **)block;
        return block;
    }
    return carve(index);
}

void wasm_free(void *pointer, size_t size, size_t alignment)
{
    if (pointer == NULL) return;
    if (alignment == 0u) alignment = 1u;
    unsigned index = size_class(size, alignment);
    if (index >= CLASSES) return;
    *(void **)pointer = free_lists[index];
    free_lists[index] = pointer;
}

/* ta_tinyscript_allocator guarantees alignment is a power of two at most 8,
 * and MIN_SHIFT = 4 rounds every block up to at least 16 bytes, so release
 * always resolves the exact class that allocate carved. */
static void *allocator_allocate(void *context, size_t size, size_t alignment)
{
    (void)context;
    return wasm_alloc(size, alignment);
}

static void allocator_release(void *context, void *pointer, size_t size)
{
    (void)context;
    wasm_free(pointer, size, 8u);
}

static uint8_t *compile_scratch;
static uint8_t *image_storage;
static uint8_t *module_storage;
static uint8_t *executor_storage;
static uint8_t *host_packet;
static uint8_t *host_scratch;
static uint8_t *result_storage;
static uint8_t *cbor_scratch;
static ta_tinyscript_executor *shared_executor;
static ta_tinyscript_module *active_module;
static ta_tinyscript_invocation *active_realm;
static ta_tinyscript_outcome last_outcome;
static const uint8_t *output_pointer;
static size_t output_length;
static uint32_t output_kind;
static ta_tinyscript_source fixture_files[MAX_FIXTURE_FILES];
static uint32_t fixture_count;

static uint8_t *duplicate_bytes(const uint8_t *source, size_t length)
{
    size_t size = length > 0u ? length : 1u;
    uint8_t *copy = wasm_alloc(size, 8u);
    if (copy == NULL) return NULL;
    for (size_t index = 0; index < length; ++index) copy[index] = source[index];
    return copy;
}

void tinyscript_clear_files(void)
{
    for (uint32_t index = 0; index < fixture_count; ++index) {
        if (fixture_files[index].name.data != NULL) {
            size_t name_size = fixture_files[index].name.length > 0u ? fixture_files[index].name.length : 1u;
            wasm_free((void *)(uintptr_t)fixture_files[index].name.data, name_size, 8u);
        }
        if (fixture_files[index].text.data != NULL) {
            size_t text_size = fixture_files[index].text.length > 0u ? fixture_files[index].text.length : 1u;
            wasm_free((void *)(uintptr_t)fixture_files[index].text.data, text_size, 8u);
        }
        fixture_files[index] = (ta_tinyscript_source){0};
    }
    fixture_count = 0u;
}

uint32_t tinyscript_add_file(const uint8_t *name, size_t name_length)
{
    if (fixture_count >= MAX_FIXTURE_FILES) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    uint8_t *copy = duplicate_bytes(name, name_length);
    if (copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    fixture_files[fixture_count].name = (ta_tinyscript_bytes){copy, name_length};
    fixture_files[fixture_count].text = (ta_tinyscript_bytes){NULL, 0u};
    fixture_count++;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint32_t tinyscript_set_file_body(const uint8_t *body, size_t body_length)
{
    if (fixture_count == 0u) return (uint32_t)TA_TINYSCRIPT_INVALID;
    ta_tinyscript_source *slot = &fixture_files[fixture_count - 1u];
    uint8_t *copy = duplicate_bytes(body, body_length);
    if (copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    if (slot->text.data != NULL) {
        size_t previous_size = slot->text.length > 0u ? slot->text.length : 1u;
        wasm_free((void *)(uintptr_t)slot->text.data, previous_size, 8u);
    }
    slot->text = (ta_tinyscript_bytes){copy, body_length};
    return (uint32_t)TA_TINYSCRIPT_OK;
}

static int ensure_buffers(void)
{
    if (!compile_scratch) compile_scratch = wasm_alloc(COMPILE_SCRATCH_BYTES, 8u);
    if (!image_storage) image_storage = wasm_alloc(IMAGE_BYTES, 8u);
    if (!module_storage) module_storage = wasm_alloc(MODULE_BYTES, 8u);
    if (!executor_storage) executor_storage = wasm_alloc(EXECUTOR_BYTES, 8u);
    if (!host_packet) host_packet = wasm_alloc(HOST_BUFFER_BYTES, 8u);
    if (!host_scratch) host_scratch = wasm_alloc(HOST_BUFFER_BYTES, 8u);
    if (!result_storage) result_storage = wasm_alloc(RESULT_BYTES, 8u);
    if (!cbor_scratch) cbor_scratch = wasm_alloc(SCRATCH_BYTES, 8u);
    if (!compile_scratch || !image_storage || !module_storage || !executor_storage ||
        !host_packet || !host_scratch || !result_storage || !cbor_scratch) {
        return 0;
    }
    if (!shared_executor) {
        ta_tinyscript_executor_request request = {
            .workspace = {executor_storage, EXECUTOR_BYTES, 0},
            .allocator = {NULL, allocator_allocate, allocator_release},
            .compile_cache_bytes = COMPILE_CACHE_BYTES,
        };
        if (ta_tinyscript_open_executor(&request, &shared_executor) != TA_TINYSCRIPT_OK) return 0;
    }
    return 1;
}

static void set_text(const char *message)
{
    size_t index = 0;
    if (message != NULL) {
        while (message[index] != '\0' && index < RESULT_BYTES) {
            result_storage[index] = (uint8_t)message[index];
            index++;
        }
    }
    output_pointer = result_storage;
    output_length = index;
    output_kind = OUTPUT_TEXT;
}

static void copy_output(ta_tinyscript_bytes bytes, uint32_t kind)
{
    size_t count = bytes.length < RESULT_BYTES ? bytes.length : RESULT_BYTES;
    for (size_t index = 0; index < count; ++index) result_storage[index] = bytes.data[index];
    output_pointer = result_storage;
    output_length = count;
    output_kind = kind;
}

static void read_done_output(void)
{
    ta_tinyscript_buffer output = {result_storage, RESULT_BYTES, 0};
    ta_tinyscript_buffer scratch = {cbor_scratch, SCRATCH_BYTES, 0};
    ta_tinyscript_status read_status = ta_tinyscript_read_result_cbor(active_realm, scratch, &output);
    if (read_status == TA_TINYSCRIPT_OK) {
        output_pointer = result_storage;
        output_length = output.length;
        output_kind = OUTPUT_CBOR;
        return;
    }
    if (read_status == TA_TINYSCRIPT_UNSUPPORTED) {
        set_text("result cannot be represented as data");
        return;
    }
    output_pointer = result_storage;
    output_length = 0;
    output_kind = OUTPUT_NONE;
}

static void read_thrown_output(void)
{
    ta_tinyscript_buffer storage = {cbor_scratch, SCRATCH_BYTES, 0};
    ta_tinyscript_exception exception = {0};
    if (ta_tinyscript_read_exception(active_realm, &storage, &exception) != TA_TINYSCRIPT_OK) {
        set_text("uncaught exception");
        return;
    }
    size_t position = 0;
    ta_tinyscript_buffer head = {result_storage, RESULT_BYTES, 0};
    if (exception.name.length > 0 && ta_tinyscript_encode_utf8(exception.name, &head) == TA_TINYSCRIPT_OK) {
        position = head.length;
    }
    if (exception.message.length > 0) {
        if (position > 0 && position + 2u < RESULT_BYTES) {
            result_storage[position++] = ':';
            result_storage[position++] = ' ';
        }
        ta_tinyscript_buffer tail = {result_storage + position, RESULT_BYTES - position, 0};
        if (ta_tinyscript_encode_utf8(exception.message, &tail) == TA_TINYSCRIPT_OK) {
            position += tail.length;
        }
    }
    if (position == 0) {
        set_text("uncaught exception");
        return;
    }
    output_pointer = result_storage;
    output_length = position;
    output_kind = OUTPUT_TEXT;
}

void tinyscript_close(void)
{
    if (active_realm != NULL) {
        ta_tinyscript_close_realm(active_realm);
        active_realm = NULL;
    }
    active_module = NULL;
}

static uint32_t open_realm_for_module(void)
{
    if (active_realm != NULL) {
        ta_tinyscript_close_realm(active_realm);
        active_realm = NULL;
    }
    ta_tinyscript_realm_request open = {
        .module = active_module,
        .workspace = {NULL, REALM_LIMIT_BYTES, 0},
        .slot_count = 0,
        .executor = shared_executor,
    };
    ta_tinyscript_status status = ta_tinyscript_open_realm(&open, &active_realm);
    if (status != TA_TINYSCRIPT_OK) {
        set_text("failed to open realm");
        return (uint32_t)status;
    }
    status = ta_tinyscript_set_host_buffers(active_realm,
        (ta_tinyscript_buffer){host_packet, HOST_BUFFER_BYTES, 0},
        (ta_tinyscript_buffer){host_scratch, HOST_BUFFER_BYTES, 0});
    if (status != TA_TINYSCRIPT_OK) {
        ta_tinyscript_close_realm(active_realm);
        active_realm = NULL;
        set_text("failed to configure host buffers");
        return (uint32_t)status;
    }
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint32_t tinyscript_compile(const uint8_t *source, size_t length, uint32_t mode)
{
    if (!ensure_buffers()) {
        set_text("out of WebAssembly memory");
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    tinyscript_close();
    static const uint8_t playground_name[] = "workload.ts";
    static const uint8_t test_name[] = "test.js";
    static const uint8_t main_name[] = "main";
    const uint8_t *name_bytes = mode == MODE_PLAYGROUND ? playground_name : test_name;
    size_t name_length = mode == MODE_PLAYGROUND ? (sizeof playground_name - 1u) : (sizeof test_name - 1u);
    ta_tinyscript_source input = {
        .name = {name_bytes, name_length},
        .text = {source, length},
    };
    ta_tinyscript_script script_entry = {
        .source = 0u,
        .export_name = {main_name, sizeof main_name - 1u},
    };
    ta_tinyscript_compile_request request = {
        .sources = &input,
        .source_count = 1u,
        .workspace = {compile_scratch, COMPILE_SCRATCH_BYTES, 0},
        .files = fixture_count > 0u ? fixture_files : NULL,
        .file_count = fixture_count,
        .scripts = mode == MODE_SCRIPT ? &script_entry : NULL,
        .script_count = mode == MODE_SCRIPT ? 1u : 0u,
    };
    ta_tinyscript_compile_result compiled = {
        .image = {image_storage, IMAGE_BYTES, 0},
    };
    ta_tinyscript_status status = ta_tinyscript_compile(&request, &compiled);
    if (status != TA_TINYSCRIPT_OK) {
        set_text(compiled.diagnostic.message != NULL ? compiled.diagnostic.message : "compilation failed");
        return (uint32_t)status;
    }
    ta_tinyscript_prepare_request prepare = {
        .image = {image_storage, compiled.image.length},
        .workspace = {module_storage, MODULE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared = {0};
    status = ta_tinyscript_prepare(&prepare, &prepared);
    if (status != TA_TINYSCRIPT_OK) {
        set_text(prepared.diagnostic.message != NULL ? prepared.diagnostic.message : "prepare failed");
        return (uint32_t)status;
    }
    active_module = prepared.module;
    if (mode == MODE_PLAYGROUND) {
        uint32_t opened = open_realm_for_module();
        if (opened != (uint32_t)TA_TINYSCRIPT_OK) {
            active_module = NULL;
            return opened;
        }
    }
    output_length = 0;
    output_kind = OUTPUT_NONE;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint32_t tinyscript_start(uint32_t mode)
{
    static const uint8_t main_name[] = "main";
    if (mode == MODE_PLAYGROUND) {
        if (active_realm == NULL) {
            set_text("no open realm");
            return (uint32_t)TA_TINYSCRIPT_INVALID;
        }
        ta_tinyscript_call_request call = {
            .name = {main_name, sizeof main_name - 1u},
        };
        ta_tinyscript_status status = ta_tinyscript_call(active_realm, &call);
        if (status != TA_TINYSCRIPT_OK) {
            set_text("export main() not found or invalid");
            return (uint32_t)status;
        }
        return (uint32_t)TA_TINYSCRIPT_OK;
    }
    if (active_module == NULL) {
        set_text("no prepared module");
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    if (active_realm != NULL) {
        ta_tinyscript_close_realm(active_realm);
        active_realm = NULL;
    }
    ta_tinyscript_invoke_request invoke = {
        .name = {main_name, sizeof main_name - 1u},
        .workspace = {NULL, REALM_LIMIT_BYTES, 0},
        .executor = shared_executor,
    };
    ta_tinyscript_status status = ta_tinyscript_start_program(active_module, &invoke, &active_realm);
    if (status != TA_TINYSCRIPT_OK) {
        set_text("failed to start program");
        return (uint32_t)status;
    }
    status = ta_tinyscript_set_host_buffers(active_realm,
        (ta_tinyscript_buffer){host_packet, HOST_BUFFER_BYTES, 0},
        (ta_tinyscript_buffer){host_scratch, HOST_BUFFER_BYTES, 0});
    if (status != TA_TINYSCRIPT_OK) {
        ta_tinyscript_close_realm(active_realm);
        active_realm = NULL;
        set_text("failed to configure host buffers");
        return (uint32_t)status;
    }
    output_length = 0;
    output_kind = OUTPUT_NONE;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint32_t tinyscript_step(uint32_t fuel)
{
    if (active_realm == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    ta_tinyscript_status status = ta_tinyscript_run(active_realm, (uint64_t)fuel, &last_outcome);
    if (status == TA_TINYSCRIPT_DONE) {
        read_done_output();
    } else if (status == TA_TINYSCRIPT_THROWN) {
        read_thrown_output();
    } else if (status == TA_TINYSCRIPT_UNSUPPORTED) {
        if (last_outcome.message.length > 0) copy_output(last_outcome.message, OUTPUT_TEXT);
        else set_text("unsupported feature");
    } else if (status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_NOTIFY) {
        copy_output(last_outcome.message, OUTPUT_CBOR);
    } else if (status == TA_TINYSCRIPT_SUSPENDED) {
        set_text("generators are not supported in the playground");
    } else if (status == TA_TINYSCRIPT_LIMIT) {
        set_text("memory or execution limit exceeded");
    } else if (status == TA_TINYSCRIPT_TRAP) {
        set_text("runtime trap");
    }
    return (uint32_t)status;
}

uint32_t tinyscript_reply(const uint8_t *message, size_t length)
{
    if (active_realm == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    return (uint32_t)ta_tinyscript_reply(active_realm, (ta_tinyscript_bytes){message, length});
}

uint32_t tinyscript_compile_wasm_host(const uint8_t *source, size_t length, uint32_t debug)
{
    if (!ensure_buffers()) {
        set_text("out of WebAssembly memory");
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    static const uint8_t program_name[] = "program.ts";
    ta_tinyscript_source input = {
        .name = {program_name, sizeof program_name - 1u},
        .text = {source, length},
    };
    ta_tinyscript_compile_request request = {
        .sources = &input,
        .source_count = 1u,
        .debug = debug ? 1u : 0u,
        .workspace = {compile_scratch, COMPILE_SCRATCH_BYTES, 0},
        .target = (uint32_t)TA_TINYSCRIPT_TARGET_WASM,
    };
    ta_tinyscript_compile_result compiled = {
        .image = {image_storage, IMAGE_BYTES, 0},
    };
    ta_tinyscript_status status = ta_tinyscript_compile(&request, &compiled);
    if (status != TA_TINYSCRIPT_OK) {
        set_text(compiled.diagnostic.message != NULL ? compiled.diagnostic.message : "compilation failed");
        return (uint32_t)status;
    }
    output_pointer = image_storage;
    output_length = compiled.image.length;
    output_kind = OUTPUT_WASM;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint32_t tinyscript_load_image(const uint8_t *image, size_t length)
{
    if (!ensure_buffers()) {
        set_text("out of WebAssembly memory");
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    if (image == NULL || length == 0u || length > IMAGE_BYTES) {
        set_text("precompiled image exceeds buffer limit");
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    tinyscript_close();
    for (size_t index = 0; index < length; ++index) image_storage[index] = image[index];
    ta_tinyscript_prepare_request prepare = {
        .image = {image_storage, length},
        .workspace = {module_storage, MODULE_BYTES, 0},
    };
    ta_tinyscript_prepare_result prepared = {0};
    ta_tinyscript_status status = ta_tinyscript_prepare(&prepare, &prepared);
    if (status != TA_TINYSCRIPT_OK) {
        set_text(prepared.diagnostic.message != NULL ? prepared.diagnostic.message : "prepare failed");
        return (uint32_t)status;
    }
    active_module = prepared.module;
    uint32_t opened = open_realm_for_module();
    if (opened != (uint32_t)TA_TINYSCRIPT_OK) {
        active_module = NULL;
        return opened;
    }
    output_length = 0;
    output_kind = OUTPUT_NONE;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

uint64_t tinyscript_last_instructions(void) { return last_outcome.instructions; }

size_t tinyscript_collect_bytes(void)
{
    if (active_realm == NULL || cbor_scratch == NULL) return 0u;
    ta_tinyscript_collection stats = {0};
    ta_tinyscript_status status = ta_tinyscript_collect(
        active_realm, (ta_tinyscript_buffer){cbor_scratch, SCRATCH_BYTES, 0}, &stats);
    if (status != TA_TINYSCRIPT_OK) return 0u;
    return stats.after_bytes;
}

const uint8_t *tinyscript_output_data(void) { return output_pointer != NULL ? output_pointer : result_storage; }
size_t tinyscript_output_length(void) { return output_length; }
uint32_t tinyscript_output_kind(void) { return output_kind; }
