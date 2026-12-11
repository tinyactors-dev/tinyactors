/*
 * Freestanding WebAssembly C layer for @tinyactors/tinyscript.
 *
 * Calls only tinyscript's public C API (tinyscript/include/tinyscript.h) and
 * imports nothing from the WebAssembly host. JavaScript reads no struct of
 * tinyscript's: inputs cross through one growable scratch buffer, byte outputs
 * through one growable output buffer, and structured scalars through a fixed
 * word array (ts_js_info). Every function takes at most three parameters.
 */
#include "js.h"

enum {
    WASM_PAGE = 65536u,
    MIN_SHIFT = 4u,
    CLASSES = 27u,
    INFO_WORDS = 16u,
    INITIAL_BUFFER_BYTES = 4096u,
    DEFAULT_ENGINE_WORKSPACE = 512u * 1024u,
    MIN_ENGINE_WORKSPACE = 256u * 1024u,
    DEFAULT_HOST_PACKET = 64u * 1024u,
    DEFAULT_HOST_SCRATCH = 512u * 1024u,
    SCOPE_KEY_BYTES = 32u,
    RELOAD_HEADER_BYTES = 40u,
    RESUME_HEADER_BYTES = 8u,
    CALL_HEADER_BYTES = 4u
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

static size_t class_size(unsigned index)
{
    return (size_t)1u << (index + MIN_SHIFT);
}

static void *carve(unsigned index)
{
    size_t size = class_size(index);
    size_t alignment = size < WASM_PAGE ? size : WASM_PAGE;
    if (heap_next == 0u) {
        heap_next = (uintptr_t)&__heap_base;
        heap_limit = (uintptr_t)__builtin_wasm_memory_size(0) * WASM_PAGE;
    }
    uintptr_t start = (heap_next + (alignment - 1u)) & ~(uintptr_t)(alignment - 1u);
    uintptr_t end = start + size;
    if (end < start) return NULL;
    if (end > heap_limit) {
        /* typescript-vm.c may also call memory.grow independently; never claim
         * pages grown past our own heap_limit. */
        size_t pages = (size + WASM_PAGE - 1u) / WASM_PAGE;
        size_t previous_pages = __builtin_wasm_memory_grow(0, pages);
        if (previous_pages == (size_t)-1) return NULL;
        start = (uintptr_t)previous_pages * WASM_PAGE;
        end = start + size;
        if (end < start) return NULL;
        heap_limit = start + pages * WASM_PAGE;
    }
    heap_next = end;
    return (void *)start;
}

void *ts_js_alloc(size_t size, size_t alignment)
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

void ts_js_free(void *pointer, size_t size)
{
    if (pointer == NULL) return;
    unsigned index = size_class(size, 8u);
    if (index >= CLASSES) return;
    *(void **)pointer = free_lists[index];
    free_lists[index] = pointer;
}

/* ta_tinyscript_allocator guarantees alignment is a power of two at most 8,
 * and MIN_SHIFT = 4 rounds every block up to at least 16 bytes, so release
 * always resolves the exact size class that allocate carved. */
static void *allocator_allocate(void *context, size_t size, size_t alignment)
{
    (void)context;
    return ts_js_alloc(size, alignment);
}

static void allocator_release(void *context, void *pointer, size_t size)
{
    (void)context;
    ts_js_free(pointer, size);
}

static ta_tinyscript_allocator host_allocator(void)
{
    return (ta_tinyscript_allocator){NULL, allocator_allocate, allocator_release};
}

void ts_js_copy(uint8_t *destination, const uint8_t *source, size_t length)
{
    for (size_t index = 0; index < length; ++index) destination[index] = source[index];
}

static size_t string_length(const char *text)
{
    if (text == NULL) return 0u;
    size_t count = 0u;
    while (text[count] != '\0') count++;
    return count;
}

static uint32_t read_u32(const uint8_t *bytes)
{
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8u) |
           ((uint32_t)bytes[2] << 16u) | ((uint32_t)bytes[3] << 24u);
}

static uint64_t read_u64(const uint8_t *bytes)
{
    return (uint64_t)read_u32(bytes) | ((uint64_t)read_u32(bytes + 4u) << 32u);
}

int ts_js_reserve(ts_bytes_buffer *buffer, size_t need)
{
    if (need <= buffer->capacity) return 1;
    size_t capacity = buffer->capacity < INITIAL_BUFFER_BYTES ? INITIAL_BUFFER_BYTES : buffer->capacity;
    while (capacity < need) {
        if (capacity > ((size_t)1u << 29u)) {
            capacity = need;
            break;
        }
        capacity *= 2u;
    }
    uint8_t *grown = ts_js_alloc(capacity, 8u);
    if (grown == NULL) return 0;
    if (buffer->data != NULL) {
        ts_js_copy(grown, buffer->data, buffer->length);
        ts_js_free(buffer->data, buffer->capacity);
    }
    buffer->data = grown;
    buffer->capacity = capacity;
    return 1;
}

static uint8_t *duplicate_bytes(const uint8_t *source, size_t length)
{
    size_t allocation = length > 0u ? length : 1u;
    uint8_t *copy = ts_js_alloc(allocation, 8u);
    if (copy == NULL) return NULL;
    ts_js_copy(copy, source, length);
    return copy;
}

static void free_duplicated_bytes(const uint8_t *pointer, size_t length)
{
    if (pointer == NULL) return;
    size_t allocation = length > 0u ? length : 1u;
    ts_js_free((void *)(uintptr_t)pointer, allocation);
}

/* ------------------------------------------------------------------------
 * Shared scratch, output, temporary storage, and info words
 */

static ts_bytes_buffer scratch_buffer;
static ts_bytes_buffer output_buffer;
static ts_bytes_buffer temp_buffer;
static uint32_t info_words[INFO_WORDS];
static double last_number;

uint8_t *ts_js_scratch_data(void) { return scratch_buffer.data; }
size_t ts_js_scratch_capacity(void) { return scratch_buffer.capacity; }
ts_bytes_buffer *ts_js_output_buffer(void) { return &output_buffer; }
uint32_t *ts_js_info_words(void) { return info_words; }

TS_JS uint8_t *ts_js_scratch(size_t need)
{
    size_t request = need > 0u ? need : 1u;
    if (!ts_js_reserve(&scratch_buffer, request)) return NULL;
    return scratch_buffer.data;
}

TS_JS const uint8_t *ts_js_output_pointer(void) { return output_buffer.data; }
TS_JS size_t ts_js_output_length(void) { return output_buffer.length; }
TS_JS const uint32_t *ts_js_info(void) { return info_words; }
TS_JS double ts_js_number(void) { return last_number; }

void ts_js_set_diagnostic(ta_tinyscript_status status, const ta_tinyscript_diagnostic *diagnostic)
{
    size_t message_length = diagnostic != NULL ? string_length(diagnostic->message) : 0u;
    size_t name_length = diagnostic != NULL ? diagnostic->name.length : 0u;
    size_t total = message_length + name_length;
    output_buffer.length = 0u;
    if (total > 0u && ts_js_reserve(&output_buffer, total)) {
        if (message_length > 0u) {
            ts_js_copy(output_buffer.data, (const uint8_t *)diagnostic->message, message_length);
        }
        if (name_length > 0u) {
            ts_js_copy(output_buffer.data + message_length, diagnostic->name.data, name_length);
        }
        output_buffer.length = total;
    } else {
        message_length = 0u;
        name_length = 0u;
    }
    info_words[0] = (uint32_t)status;
    info_words[1] = diagnostic != NULL ? diagnostic->source : 0u;
    info_words[2] = diagnostic != NULL ? diagnostic->offset : 0u;
    info_words[3] = 0u;
    info_words[4] = (uint32_t)message_length;
    info_words[5] = (uint32_t)message_length;
    info_words[6] = (uint32_t)name_length;
}

/* ------------------------------------------------------------------------
 * Version and capability
 */

TS_JS uint32_t ts_js_version(void)
{
    ta_tinyscript_version_number version = ta_tinyscript_version();
    uint32_t protocol = ta_tinyscript_host_protocol_version();
    info_words[0] = version.major;
    info_words[1] = version.minor;
    info_words[2] = version.patch;
    info_words[3] = protocol;
    info_words[4] = ts_js_has_compiler();
    return protocol;
}

/* ------------------------------------------------------------------------
 * Programs
 */

typedef struct {
    ta_tinyscript_program *program;
    uint8_t *image;
    size_t image_length;
} js_program;

TS_JS void *ts_js_program_open(uint32_t image_length)
{
    if (image_length == 0u || scratch_buffer.data == NULL || image_length > scratch_buffer.capacity) {
        ta_tinyscript_diagnostic diagnostic = {"image bytes missing or empty", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_INVALID, &diagnostic);
        return NULL;
    }
    js_program *wrapper = ts_js_alloc(sizeof *wrapper, 8u);
    if (wrapper == NULL) {
        ta_tinyscript_diagnostic diagnostic = {"out of WebAssembly memory", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_LIMIT, &diagnostic);
        return NULL;
    }
    uint8_t *image_copy = duplicate_bytes(scratch_buffer.data, image_length);
    if (image_copy == NULL) {
        ts_js_free(wrapper, sizeof *wrapper);
        ta_tinyscript_diagnostic diagnostic = {"out of WebAssembly memory", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_LIMIT, &diagnostic);
        return NULL;
    }
    ta_tinyscript_program_request request = {
        .image = {image_copy, image_length},
        .allocator = host_allocator(),
    };
    ta_tinyscript_program *program = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_program_open(&request, &program, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        ts_js_set_diagnostic(status, &diagnostic);
        free_duplicated_bytes(image_copy, image_length);
        ts_js_free(wrapper, sizeof *wrapper);
        return NULL;
    }
    wrapper->program = program;
    wrapper->image = image_copy;
    wrapper->image_length = image_length;
    return wrapper;
}

TS_JS void ts_js_program_close(void *handle)
{
    js_program *wrapper = (js_program *)handle;
    if (wrapper == NULL) return;
    ta_tinyscript_program_close(wrapper->program);
    free_duplicated_bytes(wrapper->image, wrapper->image_length);
    ts_js_free(wrapper, sizeof *wrapper);
}

TS_JS uint32_t ts_js_program_disassemble(void *handle)
{
    js_program *wrapper = (js_program *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    output_buffer.length = 0u;
    if (!ts_js_reserve(&output_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_buffer target = {output_buffer.data, output_buffer.capacity, 0u};
    ta_tinyscript_status status = ta_tinyscript_disassemble(wrapper->program, &target);
    if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
        if (!ts_js_reserve(&output_buffer, target.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        target = (ta_tinyscript_buffer){output_buffer.data, output_buffer.capacity, 0u};
        status = ta_tinyscript_disassemble(wrapper->program, &target);
    }
    output_buffer.length = status == TA_TINYSCRIPT_OK ? target.length : 0u;
    return (uint32_t)status;
}

/* ------------------------------------------------------------------------
 * Engines
 */

typedef struct {
    ta_tinyscript_engine *engine;
    uint8_t *workspace;
    size_t workspace_length;
} js_engine;

TS_JS void *ts_js_engine_open(void)
{
    if (scratch_buffer.data == NULL || scratch_buffer.capacity < 24u) {
        info_words[0] = (uint32_t)TA_TINYSCRIPT_INVALID;
        return NULL;
    }
    uint32_t workspace_bytes = read_u32(scratch_buffer.data);
    uint32_t compile_cache_bytes = read_u32(scratch_buffer.data + 4u);
    uint32_t max_call_depth = read_u32(scratch_buffer.data + 8u);
    uint32_t host_packet_bytes = read_u32(scratch_buffer.data + 12u);
    uint32_t host_scratch_bytes = read_u32(scratch_buffer.data + 16u);
    uint32_t host_hooks = read_u32(scratch_buffer.data + 20u);

    if (workspace_bytes == 0u) workspace_bytes = DEFAULT_ENGINE_WORKSPACE;
    if (workspace_bytes < MIN_ENGINE_WORKSPACE) workspace_bytes = MIN_ENGINE_WORKSPACE;
    if (host_packet_bytes == 0u) host_packet_bytes = DEFAULT_HOST_PACKET;
    if (host_scratch_bytes == 0u) host_scratch_bytes = DEFAULT_HOST_SCRATCH;

    js_engine *wrapper = ts_js_alloc(sizeof *wrapper, 8u);
    if (wrapper == NULL) {
        info_words[0] = (uint32_t)TA_TINYSCRIPT_LIMIT;
        return NULL;
    }
    uint8_t *workspace = ts_js_alloc(workspace_bytes, 8u);
    if (workspace == NULL) {
        ts_js_free(wrapper, sizeof *wrapper);
        info_words[0] = (uint32_t)TA_TINYSCRIPT_LIMIT;
        return NULL;
    }
    ta_tinyscript_engine_request request = {
        .workspace = {workspace, workspace_bytes, 0u},
        .allocator = host_allocator(),
        .compile_cache_bytes = compile_cache_bytes,
        .max_call_depth = max_call_depth,
        .host_packet = {NULL, host_packet_bytes, 0u},
        .host_scratch = {NULL, host_scratch_bytes, 0u},
        .host_hooks = host_hooks,
    };
    ta_tinyscript_engine *engine = NULL;
    ta_tinyscript_status status = ta_tinyscript_engine_open(&request, &engine);
    if (status != TA_TINYSCRIPT_OK) {
        ts_js_free(workspace, workspace_bytes);
        ts_js_free(wrapper, sizeof *wrapper);
        info_words[0] = (uint32_t)status;
        return NULL;
    }
    wrapper->engine = engine;
    wrapper->workspace = workspace;
    wrapper->workspace_length = workspace_bytes;
    return wrapper;
}

TS_JS uint32_t ts_js_engine_close(void *handle)
{
    js_engine *wrapper = (js_engine *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    ta_tinyscript_status status = ta_tinyscript_engine_close(wrapper->engine);
    if (status == TA_TINYSCRIPT_OK) {
        ts_js_free(wrapper->workspace, wrapper->workspace_length);
        ts_js_free(wrapper, sizeof *wrapper);
    }
    return (uint32_t)status;
}

/* ------------------------------------------------------------------------
 * Sessions, staging for open/reload, and offload
 */

typedef struct {
    ta_tinyscript_bytes input;
    ta_tinyscript_bytes *cli_arguments;
    uint32_t cli_argument_count;
    uint32_t cli_argument_capacity;
    ta_tinyscript_time_zone *time_zone;
    ta_tinyscript_zone_transition *transitions;
    uint32_t transition_count;
} session_owned;

typedef struct {
    ta_tinyscript_session *session;
    session_owned owned;
} js_session;

static session_owned staged_session;

static void free_session_owned(session_owned *owned)
{
    free_duplicated_bytes(owned->input.data, owned->input.length);
    for (uint32_t index = 0u; index < owned->cli_argument_count; ++index) {
        free_duplicated_bytes(owned->cli_arguments[index].data, owned->cli_arguments[index].length);
    }
    if (owned->cli_arguments != NULL) {
        ts_js_free(owned->cli_arguments, owned->cli_argument_capacity * sizeof(ta_tinyscript_bytes));
    }
    if (owned->transitions != NULL) {
        ts_js_free(owned->transitions, owned->transition_count * sizeof(ta_tinyscript_zone_transition));
    }
    if (owned->time_zone != NULL) {
        ts_js_free(owned->time_zone, sizeof(ta_tinyscript_time_zone));
    }
    *owned = (session_owned){0};
}

TS_JS void ts_js_session_stage_reset(void)
{
    free_session_owned(&staged_session);
}

TS_JS uint32_t ts_js_session_stage_input(uint32_t length)
{
    if (length > scratch_buffer.capacity || (length > 0u && scratch_buffer.data == NULL)) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    free_duplicated_bytes(staged_session.input.data, staged_session.input.length);
    staged_session.input = (ta_tinyscript_bytes){NULL, 0u};
    uint8_t *copy = duplicate_bytes(scratch_buffer.data, length);
    if (copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    staged_session.input = (ta_tinyscript_bytes){copy, length};
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS uint32_t ts_js_session_stage_cli_argument(uint32_t length)
{
    if (length > scratch_buffer.capacity || (length > 0u && scratch_buffer.data == NULL)) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    if (staged_session.cli_argument_count == staged_session.cli_argument_capacity) {
        uint32_t next_capacity = staged_session.cli_argument_capacity == 0u ? 8u : staged_session.cli_argument_capacity * 2u;
        ta_tinyscript_bytes *grown = ts_js_alloc(next_capacity * sizeof(ta_tinyscript_bytes), 8u);
        if (grown == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        for (uint32_t index = 0u; index < staged_session.cli_argument_count; ++index) {
            grown[index] = staged_session.cli_arguments[index];
        }
        if (staged_session.cli_arguments != NULL) {
            ts_js_free(staged_session.cli_arguments, staged_session.cli_argument_capacity * sizeof(ta_tinyscript_bytes));
        }
        staged_session.cli_arguments = grown;
        staged_session.cli_argument_capacity = next_capacity;
    }
    uint8_t *copy = duplicate_bytes(scratch_buffer.data, length);
    if (copy == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    staged_session.cli_arguments[staged_session.cli_argument_count++] = (ta_tinyscript_bytes){copy, length};
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS uint32_t ts_js_session_stage_time_zone(int32_t initial_offset, uint32_t transition_count)
{
    size_t need = (size_t)transition_count * 16u;
    if (transition_count > 0u && (scratch_buffer.data == NULL || need > scratch_buffer.capacity)) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    if (staged_session.transitions != NULL) {
        ts_js_free(staged_session.transitions, staged_session.transition_count * sizeof(ta_tinyscript_zone_transition));
        staged_session.transitions = NULL;
        staged_session.transition_count = 0u;
    }
    if (staged_session.time_zone != NULL) {
        ts_js_free(staged_session.time_zone, sizeof(ta_tinyscript_time_zone));
        staged_session.time_zone = NULL;
    }
    ta_tinyscript_time_zone *zone = ts_js_alloc(sizeof *zone, 8u);
    if (zone == NULL) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_zone_transition *transitions = NULL;
    if (transition_count > 0u) {
        transitions = ts_js_alloc((size_t)transition_count * sizeof *transitions, 8u);
        if (transitions == NULL) {
            ts_js_free(zone, sizeof *zone);
            return (uint32_t)TA_TINYSCRIPT_LIMIT;
        }
        for (uint32_t index = 0u; index < transition_count; ++index) {
            const uint8_t *entry = scratch_buffer.data + (size_t)index * 16u;
            transitions[index].instant = (int64_t)read_u64(entry);
            transitions[index].offset = (int32_t)read_u32(entry + 8u);
        }
    }
    zone->transitions = transitions;
    zone->count = transition_count;
    zone->initial_offset = initial_offset;
    staged_session.time_zone = zone;
    staged_session.transitions = transitions;
    staged_session.transition_count = transition_count;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS void *ts_js_session_open(void *engine_handle, void *program_handle, uint32_t max_heap_bytes)
{
    js_engine *engine = (js_engine *)engine_handle;
    js_program *program = (js_program *)program_handle;
    if (engine == NULL || program == NULL) {
        free_session_owned(&staged_session);
        info_words[0] = (uint32_t)TA_TINYSCRIPT_INVALID;
        return NULL;
    }
    js_session *wrapper = ts_js_alloc(sizeof *wrapper, 8u);
    if (wrapper == NULL) {
        free_session_owned(&staged_session);
        info_words[0] = (uint32_t)TA_TINYSCRIPT_LIMIT;
        return NULL;
    }
    wrapper->owned = staged_session;
    staged_session = (session_owned){0};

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
        free_session_owned(&wrapper->owned);
        ts_js_free(wrapper, sizeof *wrapper);
        info_words[0] = (uint32_t)status;
        return NULL;
    }
    wrapper->session = session;
    return wrapper;
}

TS_JS uint32_t ts_js_session_close(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    ta_tinyscript_status status = ta_tinyscript_session_close(wrapper->session);
    if (status == TA_TINYSCRIPT_OK) {
        free_session_owned(&wrapper->owned);
        ts_js_free(wrapper, sizeof *wrapper);
    }
    return (uint32_t)status;
}

TS_JS uint32_t ts_js_session_offload(void *handle, uint32_t flags, uint32_t has_scope_key)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    const uint8_t *scope_key = NULL;
    if (has_scope_key != 0u) {
        if (scratch_buffer.data == NULL || scratch_buffer.capacity < SCOPE_KEY_BYTES) {
            return (uint32_t)TA_TINYSCRIPT_INVALID;
        }
        scope_key = scratch_buffer.data;
    }
    ta_tinyscript_offload_request request = {
        .flags = flags,
        .scope_key = scope_key,
    };
    output_buffer.length = 0u;
    if (!ts_js_reserve(&output_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_buffer target = {output_buffer.data, output_buffer.capacity, 0u};
    ta_tinyscript_status status = ta_tinyscript_session_offload(wrapper->session, &request, &target);
    if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
        if (!ts_js_reserve(&output_buffer, target.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        target = (ta_tinyscript_buffer){output_buffer.data, output_buffer.capacity, 0u};
        status = ta_tinyscript_session_offload(wrapper->session, &request, &target);
    }
    output_buffer.length = status == TA_TINYSCRIPT_OK ? target.length : 0u;
    return (uint32_t)status;
}

TS_JS void *ts_js_session_reload(void *engine_handle, void *program_handle, uint32_t image_length)
{
    js_engine *engine = (js_engine *)engine_handle;
    js_program *program = (js_program *)program_handle;
    size_t need = (size_t)RELOAD_HEADER_BYTES + image_length;
    if (engine == NULL || program == NULL || scratch_buffer.data == NULL || need > scratch_buffer.capacity) {
        free_session_owned(&staged_session);
        ta_tinyscript_diagnostic diagnostic = {"reload arguments invalid", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_INVALID, &diagnostic);
        return NULL;
    }
    uint32_t max_heap_bytes = read_u32(scratch_buffer.data);
    uint32_t has_scope_key = read_u32(scratch_buffer.data + 4u);
    const uint8_t *scope_key = has_scope_key != 0u ? (scratch_buffer.data + 8u) : NULL;
    const uint8_t *image = scratch_buffer.data + RELOAD_HEADER_BYTES;

    js_session *wrapper = ts_js_alloc(sizeof *wrapper, 8u);
    if (wrapper == NULL) {
        free_session_owned(&staged_session);
        ta_tinyscript_diagnostic diagnostic = {"out of WebAssembly memory", 0u, 0u, {NULL, 0u}};
        ts_js_set_diagnostic(TA_TINYSCRIPT_LIMIT, &diagnostic);
        return NULL;
    }
    wrapper->owned = staged_session;
    staged_session = (session_owned){0};

    ta_tinyscript_reload_request request = {
        .program = program->program,
        .engine = engine->engine,
        .workspace = {NULL, max_heap_bytes, 0u},
        .time_zone = wrapper->owned.time_zone,
        .image = {image, image_length},
        .scope_key = scope_key,
        .slot_count = 0u,
        .flags = 0u,
    };
    ta_tinyscript_session *session = NULL;
    ta_tinyscript_diagnostic diagnostic = {0};
    ta_tinyscript_status status = ta_tinyscript_session_reload(&request, &session, &diagnostic);
    if (status != TA_TINYSCRIPT_OK) {
        ts_js_set_diagnostic(status, &diagnostic);
        free_session_owned(&wrapper->owned);
        ts_js_free(wrapper, sizeof *wrapper);
        return NULL;
    }
    wrapper->session = session;
    return wrapper;
}

/* ------------------------------------------------------------------------
 * Execution, host protocol, generators, jobs, GC, and reading results
 */

TS_JS uint32_t ts_js_call(void *handle, uint32_t name_length, uint32_t cbor_args_length)
{
    js_session *wrapper = (js_session *)handle;
    size_t total = (size_t)CALL_HEADER_BYTES + name_length + cbor_args_length;
    if (wrapper == NULL || scratch_buffer.data == NULL || total > scratch_buffer.capacity) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    uint32_t argument_count = read_u32(scratch_buffer.data);
    const uint8_t *name_data = scratch_buffer.data + CALL_HEADER_BYTES;
    const uint8_t *args_data = name_data + name_length;
    ta_tinyscript_call_request request = {
        .name = {name_length > 0u ? name_data : NULL, name_length},
        .argument_count = argument_count,
        .cbor_args = {cbor_args_length > 0u ? args_data : NULL, cbor_args_length},
    };
    return (uint32_t)ta_tinyscript_call(wrapper->session, &request);
}

TS_JS uint32_t ts_js_run(void *handle, uint32_t fuel_low, uint32_t fuel_high)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    uint64_t fuel = (uint64_t)fuel_low | ((uint64_t)fuel_high << 32u);
    ta_tinyscript_step step = {0};
    ta_tinyscript_status status = ta_tinyscript_run(wrapper->session, fuel, &step);

    output_buffer.length = 0u;
    if (step.message.length > 0u && step.message.data != NULL) {
        if (!ts_js_reserve(&output_buffer, step.message.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        ts_js_copy(output_buffer.data, step.message.data, step.message.length);
        output_buffer.length = step.message.length;
    }
    last_number = step.number;
    info_words[0] = (uint32_t)status;
    info_words[1] = step.has_result;
    info_words[2] = (uint32_t)step.instructions;
    info_words[3] = (uint32_t)(step.instructions >> 32u);
    info_words[4] = (uint32_t)step.request;
    info_words[5] = (uint32_t)(step.request >> 32u);
    info_words[6] = (uint32_t)output_buffer.length;
    return (uint32_t)status;
}

TS_JS uint32_t ts_js_reply(void *handle, uint32_t frame_length)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL || (frame_length > 0u && (scratch_buffer.data == NULL || frame_length > scratch_buffer.capacity))) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    return (uint32_t)ta_tinyscript_reply(wrapper->session, (ta_tinyscript_bytes){scratch_buffer.data, frame_length});
}

TS_JS uint32_t ts_js_resume(void *handle, uint32_t kind, uint32_t cbor_length)
{
    js_session *wrapper = (js_session *)handle;
    size_t total = (size_t)RESUME_HEADER_BYTES + cbor_length;
    if (wrapper == NULL || scratch_buffer.data == NULL || total > scratch_buffer.capacity) {
        return (uint32_t)TA_TINYSCRIPT_INVALID;
    }
    uint64_t request_id = read_u64(scratch_buffer.data);
    ta_tinyscript_resume_request request = {
        .kind = kind,
        .request = request_id,
        .cbor = {cbor_length > 0u ? (scratch_buffer.data + RESUME_HEADER_BYTES) : NULL, cbor_length},
    };
    return (uint32_t)ta_tinyscript_resume(wrapper->session, &request);
}

TS_JS uint32_t ts_js_cancel(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    return (uint32_t)ta_tinyscript_cancel(wrapper->session);
}

TS_JS uint32_t ts_js_run_jobs(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    return (uint32_t)ta_tinyscript_run_jobs(wrapper->session);
}

TS_JS uint32_t ts_js_end_job(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    return (uint32_t)ta_tinyscript_end_job(wrapper->session);
}

TS_JS uint32_t ts_js_collect(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    ta_tinyscript_collection stats = {0};
    ta_tinyscript_status status = ta_tinyscript_collect(wrapper->session, &stats);
    info_words[0] = (uint32_t)stats.before_bytes;
    info_words[1] = (uint32_t)stats.after_bytes;
    info_words[2] = stats.live_handles;
    return (uint32_t)status;
}

TS_JS uint32_t ts_js_read_result_cbor(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    output_buffer.length = 0u;
    if (!ts_js_reserve(&output_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_buffer target = {output_buffer.data, output_buffer.capacity, 0u};
    ta_tinyscript_status status = ta_tinyscript_read_result_cbor(wrapper->session, &target);
    if (status == TA_TINYSCRIPT_LIMIT && target.length > target.capacity) {
        if (!ts_js_reserve(&output_buffer, target.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        target = (ta_tinyscript_buffer){output_buffer.data, output_buffer.capacity, 0u};
        status = ta_tinyscript_read_result_cbor(wrapper->session, &target);
    }
    output_buffer.length = status == TA_TINYSCRIPT_OK ? target.length : 0u;
    return (uint32_t)status;
}

static int append_utf16_as_utf8(ts_bytes_buffer *destination, ta_tinyscript_bytes units, size_t *written)
{
    *written = 0u;
    if (units.length == 0u) return 1;
    size_t start = destination->length;
    ta_tinyscript_buffer slice = {
        destination->data + start,
        destination->capacity - start,
        0u,
    };
    ta_tinyscript_status status = ta_tinyscript_encode_utf8(units, &slice);
    if (status == TA_TINYSCRIPT_LIMIT && slice.length > slice.capacity) {
        if (!ts_js_reserve(destination, start + slice.length)) return 0;
        slice = (ta_tinyscript_buffer){destination->data + start, destination->capacity - start, 0u};
        status = ta_tinyscript_encode_utf8(units, &slice);
    }
    if (status != TA_TINYSCRIPT_OK) return 0;
    destination->length = start + slice.length;
    *written = slice.length;
    return 1;
}

static int append_raw_bytes(ts_bytes_buffer *destination, ta_tinyscript_bytes bytes)
{
    if (bytes.length == 0u) return 1;
    size_t start = destination->length;
    if (!ts_js_reserve(destination, start + bytes.length)) return 0;
    ts_js_copy(destination->data + start, bytes.data, bytes.length);
    destination->length = start + bytes.length;
    return 1;
}

TS_JS uint32_t ts_js_read_exception(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    if (!ts_js_reserve(&temp_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_buffer storage = {temp_buffer.data, temp_buffer.capacity, 0u};
    ta_tinyscript_exception exception = {0};
    ta_tinyscript_status status = ta_tinyscript_read_exception(wrapper->session, &storage, &exception);
    if (status == TA_TINYSCRIPT_LIMIT && storage.length > storage.capacity) {
        if (!ts_js_reserve(&temp_buffer, storage.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        storage = (ta_tinyscript_buffer){temp_buffer.data, temp_buffer.capacity, 0u};
        status = ta_tinyscript_read_exception(wrapper->session, &storage, &exception);
    }
    if (status != TA_TINYSCRIPT_OK) return (uint32_t)status;

    output_buffer.length = 0u;
    if (!ts_js_reserve(&output_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    size_t name_length = 0u;
    size_t message_length = 0u;
    if (!append_utf16_as_utf8(&output_buffer, exception.name, &name_length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    size_t message_offset = output_buffer.length;
    if (!append_utf16_as_utf8(&output_buffer, exception.message, &message_length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    size_t file_offset = output_buffer.length;
    if (!append_raw_bytes(&output_buffer, exception.file)) return (uint32_t)TA_TINYSCRIPT_LIMIT;

    info_words[0] = 0u;
    info_words[1] = (uint32_t)name_length;
    info_words[2] = (uint32_t)message_offset;
    info_words[3] = (uint32_t)message_length;
    info_words[4] = (uint32_t)file_offset;
    info_words[5] = (uint32_t)exception.file.length;
    info_words[6] = exception.line;
    info_words[7] = exception.column;
    return (uint32_t)TA_TINYSCRIPT_OK;
}

TS_JS uint32_t ts_js_read_settled(void *handle)
{
    js_session *wrapper = (js_session *)handle;
    if (wrapper == NULL) return (uint32_t)TA_TINYSCRIPT_INVALID;
    if (!ts_js_reserve(&temp_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_buffer storage = {temp_buffer.data, temp_buffer.capacity, 0u};
    ta_tinyscript_settled settled = {0};
    ta_tinyscript_status status = ta_tinyscript_read_settled(wrapper->session, &storage, &settled);
    if (status == TA_TINYSCRIPT_LIMIT && storage.length > storage.capacity) {
        if (!ts_js_reserve(&temp_buffer, storage.length)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
        storage = (ta_tinyscript_buffer){temp_buffer.data, temp_buffer.capacity, 0u};
        status = ta_tinyscript_read_settled(wrapper->session, &storage, &settled);
    }
    if (status != TA_TINYSCRIPT_OK && status != TA_TINYSCRIPT_UNSUPPORTED) return (uint32_t)status;

    output_buffer.length = 0u;
    if (!ts_js_reserve(&output_buffer, INITIAL_BUFFER_BYTES)) return (uint32_t)TA_TINYSCRIPT_LIMIT;
    size_t reason_name_length = 0u;
    size_t reason_message_length = 0u;
    if (!append_utf16_as_utf8(&output_buffer, settled.reason_name, &reason_name_length)) {
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    size_t reason_message_offset = output_buffer.length;
    if (!append_utf16_as_utf8(&output_buffer, settled.reason_message, &reason_message_length)) {
        return (uint32_t)TA_TINYSCRIPT_LIMIT;
    }
    size_t value_offset = output_buffer.length;
    size_t value_length = 0u;
    if (status == TA_TINYSCRIPT_OK) {
        if (settled.value.kind == TA_TINYSCRIPT_STRING_VALUE) {
            if (!append_utf16_as_utf8(&output_buffer, settled.value.bytes, &value_length)) {
                return (uint32_t)TA_TINYSCRIPT_LIMIT;
            }
        } else if (settled.value.kind == TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE ||
                   settled.value.kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE) {
            if (!append_raw_bytes(&output_buffer, settled.value.bytes)) {
                return (uint32_t)TA_TINYSCRIPT_LIMIT;
            }
            value_length = settled.value.bytes.length;
        }
    }
    last_number = settled.value.number;
    info_words[0] = settled.state;
    info_words[1] = (uint32_t)settled.value.kind;
    info_words[2] = 0u;
    info_words[3] = (uint32_t)reason_name_length;
    info_words[4] = (uint32_t)reason_message_offset;
    info_words[5] = (uint32_t)reason_message_length;
    info_words[6] = (uint32_t)value_offset;
    info_words[7] = (uint32_t)value_length;
    return (uint32_t)status;
}
