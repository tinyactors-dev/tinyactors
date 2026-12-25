/* tinyscript-runtime.wasm: the freestanding runtime compiled for wasm32, linked by an external
 * WebAssembly engine with a module compiled for it (--target wasm, docs/wasm-host.md).
 *
 * The engine runs the program's code. Each intrinsic the module imports is exported here under its
 * name (exports.inc, written by tools/wasm-runtime/generate.c from the intrinsic table); it pushes
 * its operands on the executor's value stack, runs the intrinsic as the run loop does
 * (ta_step_intrinsic) and returns its result. A JavaScript value thrown by an intrinsic leaves as
 * the exception tag tinyscript.exception, which the module's try_table catches. */
#include "builtin.h"
#include "runtime.h"
#include "suspend.h"
#include "memory.h"
#include "collection-limit.h"

/* -- Throwing (throw.s) ----------------------------------------------------------------------- */

/* Throws tinyscript.exception with the value's bits: the module's try_table catches it, as it
 * catches its own throw. */
_Noreturn void ta_wasm_throw(uint64_t bits, uint32_t stack);
uint32_t ta_wasm_stack_pointer(void);
uint32_t ta_wasm_stack_top(void);

/* -- The session -------------------------------------------------------------------------------- */

enum {
    TA_HOST_EXECUTOR_BYTES = 384 * 1024,
    TA_HOST_TRANSPORT_BYTES = 64 * 1024,
    /* The realm's heap, fixed: a heap from the allocator settles where an allocation overflowed, at
     * the next safe point of a nested run, where the runtime cannot collect (only at an intrinsic's
     * entry, ta_host_poll, docs/wasm-host.md, collection). Pages are touched only as the heap fills
     * them. */
    TA_HOST_HEAP_BYTES = 256 * 1024 * 1024,
    TA_HOST_NO_SLOT = 0xffff,
    /* The shadow stack's region: frames hold a function's live locals and the values below its
     * calls, a fraction of what the engine's own stack (under 1 MiB in Node.js) holds for them. */
    TA_HOST_SHADOW_BYTES = 16 * 1024 * 1024,
    /* Weighted ordinary engine frames between scheduler boundaries. Deliberately below
     * the 256 KiB engine-stack test, leaving room for the runtime and host callback. */
    TA_HOST_ENGINE_BUDGET = 128 * 1024,
};

typedef struct ta_host_code {
    struct ta_host_code *next;
    const ta_tinyscript_module *module;
    ta_binary64 *globals;
    uint32_t shadow_global;
} ta_host_code;

typedef struct {
    const ta_tinyscript_module *module;
    uint32_t slot;
} ta_host_import;

static struct {
    ta_tinyscript_engine *executor;
    ta_tinyscript_session *realm;
    ta_tinyscript_program *module;
    ta_binary64 *globals; /* The program's globals, also rooted while linked code is active. */
    /* The module's import of each intrinsic, and of a shape literal of each field count. */
    uint16_t slots[TA_ALL_INTRINSICS];
    uint16_t literals[TA_LITERAL_FIELDS + 2];
    /* The last linked/built-in module's slot for each general intrinsic. Its signature is checked
     * on a hit: frame imports can have several arities. Unlink forgets the module before release. */
    ta_host_import imports[TA_ALL_INTRINSICS];
    uint32_t status; /* Why the last trap stopped the run (ta_wasm_host_status). */
    ta_bytes reason; /* An unsupported operation's reason, UTF-8 (ta_wasm_host_reason). */
    uint32_t (*resume)(uint32_t function, ta_binary64 *saved);
    uint32_t active_continuation; /* One-based depth of the compiled frame currently on the engine. */
    uint32_t fresh_continuation; /* An initial dispatcher entry may claim its frame exactly once. */
    /* The host frame of the innermost call from the engine: its depth on the frame stack, and the
     * value stack's height beneath its operands. 0 and 0 for an export's call; a native's call of a
     * module function pushes another above the native's frame (ta_host_external_call). */
    uint32_t home, base;
    uint32_t stack; /* The C stack pointer where the engine called in, which a throw to it restores. */
    size_t collect_at; /* The heap's used bytes that make the next safe point collect first. */
    size_t collect_used; /* Payload left by the previous collection attempt, for allocation pressure. */
    /* The module's shadow stack of roots (docs/wasm-host.md, collection): its pointer's global plus
     * one (0: the module has none), the region it moves in, how deep a native's calls of the
     * module's functions are nested, and whether a drain runs them (then the outermost starts its
     * frames at the region's base). stress: collect at every that-many-th intrinsic call. */
    uint32_t shadow_global;
    uint8_t *shadow_base;
    uint32_t external_depth;
    bool draining;
    uint32_t stress, stress_count;
    /* The host frame (ta_host_frame): under an intrinsic's operands, where a guest frame it starts
     * returns or a value it throws is caught. */
    ta_prepared_function frame;
    ta_type frame_type;
    ta_buffer output; /* The last result's CBOR (ta_wasm_host_result). */
    ta_host_code *linked, *active;
    ta_host_code builtins; /* A trusted, ahead-of-time instance, not a dynamic-link callback. */
} ta_host;

extern const ta_bytes ta_builtins_wasm;

__attribute__((export_name("ta_wasm_host_builtins_image"))) const uint8_t *ta_wasm_host_builtins_image(void)
{
    return ta_builtins_wasm.data;
}

__attribute__((export_name("ta_wasm_host_builtins_length"))) uint32_t ta_wasm_host_builtins_length(void)
{
    return (uint32_t)ta_builtins_wasm.length;
}

/* Synchronous engine callbacks. Link receives [bytes, length, identity, globals]; length zero
 * releases that identity. Execute receives [identity, table slot (UINT32_MAX: main), window,
 * result lane]. UINT32_MAX-1 resumes, with the function index in the result field instead.
 * Instances belong to this runtime, never to another store or memory. */
typedef struct { ta_bytes image; const ta_tinyscript_module *module; ta_binary64 *globals; } ta_host_link_request;
typedef struct { const ta_tinyscript_module *module; uint32_t slot; ta_binary64 *window; uint32_t result; } ta_host_execute_request;
__attribute__((import_module("tinyscript_host"), import_name("link"))) uint32_t ta_host_link_code(const ta_host_link_request *request);
__attribute__((import_module("tinyscript_host"), import_name("execute"))) uint32_t ta_host_execute_code(const ta_host_execute_request *request);

static bool ta_host_linked_call(ta_tinyscript_executor *state, uint32_t function);
static bool ta_host_linked_open(ta_tinyscript_executor *state, const ta_tinyscript_module *module, ta_bytes image);
static void ta_host_linked_close(ta_tinyscript_executor *state, const ta_tinyscript_module *module);

static void ta_host_frame_function(void);
static _Noreturn void ta_host_trap(uint32_t status);

/* Shared blocks live in the instance's linear memory, not the moving session heap. The existing
 * shared-memory provider contract owns their references. The protocol id combines the descriptor's
 * address (low 32 bits) and an allocation generation, so a waiter cannot meet a recycled block.
 * Hosts resolve that wasm32 descriptor while handling atomics.* (never retain a native pointer
 * across memory.grow). The descriptor is ta_tinyscript_shared_block's wasm32 layout. */
typedef struct ta_host_shared {
    ta_tinyscript_shared_block block;
    struct ta_host_shared *next;
    uint32_t references;
} ta_host_shared;

static ta_host_shared *ta_host_shared_blocks;
static uint32_t ta_host_shared_generation;

_Static_assert(offsetof(ta_tinyscript_shared_block, id) == 16 &&
    offsetof(ta_tinyscript_shared_block, growable) == 24, "the host reads wasm32 shared descriptors");

static ta_tinyscript_shared_block *ta_host_shared_create(void *context, const ta_tinyscript_shared_request *request)
{
    (void)context;
    if (ta_host_shared_generation == UINT32_MAX) return NULL;
    ta_host_shared *made = ta_host_allocate(NULL, sizeof *made, 8);
    uint8_t *data = made ? ta_host_allocate(NULL, request->max_length, 8) : NULL;
    if (!data) {
        ta_host_release(NULL, made, sizeof *made);
        return NULL;
    }
    ta_zero(data, request->max_length);
    *made = (ta_host_shared){.block = {data, request->max_length, request->length,
        (uint64_t)++ta_host_shared_generation << 32 | (uint64_t)(uintptr_t)made, request->growable},
        .next = ta_host_shared_blocks, .references = 1};
    ta_host_shared_blocks = made;
    return &made->block;
}

static ta_tinyscript_shared_block *ta_host_shared_open(void *context, uint64_t id)
{
    (void)context;
    for (ta_host_shared *each = ta_host_shared_blocks; each; each = each->next) {
        if (each->block.id != id) continue;
        if (each->references == UINT32_MAX) return NULL;
        ++each->references;
        return &each->block;
    }
    return NULL;
}

static void ta_host_shared_release(void *context, ta_tinyscript_shared_block *block)
{
    (void)context;
    for (ta_host_shared **at = &ta_host_shared_blocks; *at; at = &(*at)->next) {
        ta_host_shared *each = *at;
        if (&each->block != block) continue;
        if (--each->references == 0) {
            *at = each->next;
            ta_host_release(NULL, block->data, block->max_length);
            ta_host_release(NULL, each, sizeof *each);
        }
        return;
    }
}

/* A block for the host to write bytes into: the module's bytes before ta_wasm_host_open. */
__attribute__((export_name("ta_wasm_host_allocate"))) void *ta_wasm_host_allocate(uint32_t size)
{
    return ta_host_allocate(NULL, size, 8);
}

__attribute__((export_name("ta_wasm_host_status"))) uint32_t ta_wasm_host_status(void)
{
    return ta_host.status;
}

/* The reason of the last trap's unsupported operation: ta_wasm_host_reason_length bytes here. */
__attribute__((export_name("ta_wasm_host_reason"))) const uint8_t *ta_wasm_host_reason(void)
{
    return ta_host.reason.data;
}

__attribute__((export_name("ta_wasm_host_reason_length"))) uint32_t ta_wasm_host_reason_length(void)
{
    return (uint32_t)ta_host.reason.length;
}

/* The executor's state while the engine runs the module's code: no frames, nothing on the stack,
 * and no collection of the executor's own, which could not see the handles the engine holds: the
 * runtime collects at an intrinsic's entry instead (ta_host_poll). */
static ta_tinyscript_engine *ta_host_state(void)
{
    ta_tinyscript_engine *state = ta_host.executor;
    state->session.collect_below = 0;
    return state;
}

static void ta_host_enter(ta_tinyscript_engine *state)
{
    ta_clear_frames(state);
    state->hot.value_count = 0;
    /* The host frame stays beneath every intrinsic the engine calls, until the next enter. */
    ta_frame *frame = ta_push_frame(state, ta_host.frame.frame_width);
    if (frame) *frame = (ta_frame){.function = &ta_host.frame, .position = TA_CONTINUATION_RETURNED, .value_base = 0,
                                   .locals = frame->locals, .segment_end = frame->segment_end};
    state->hot.status = TA_TINYSCRIPT_YIELD;
    state->session.result_type = TA_DYNAMIC;
    state->session.result_bits = 0;
    state->session.effect = (ta_tinyscript_step){0};
    state->session.resume_kind = TA_TINYSCRIPT_NEXT;
    state->session.started = true;
    state->session.collect_below = 0;
    /* The engine's code is not metered, so an intrinsic it calls takes as many steps as a nested run
     * may (d-native-fuel): with none, a compile would pause and finish in the next run, after its
     * caller's failure branch (ShadowRealm's evaluate turned its SyntaxError into a TypeError). */
    state->native.journal.fuel = UINT64_MAX / 2;
    ta_host.home = ta_host.base = 0;
    ta_host.stack = ta_wasm_stack_top();
}

/* The shadow pointer's global plus one, from split WASM or merged TSM declarations. Both have
 * eight-byte headers and section framing; neither requires engine compilation to read metadata.
 * tinyscript.shadow version 2 stores the global's index; 0 when it has none. */
static uint32_t ta_host_shadow_global(ta_bytes module)
{
    ta_input input = {module, 8, false};
    while (input.position < module.length && !input.failed) {
        uint8_t id = ta_byte(&input);
        uint32_t size = ta_unsigned(&input);
        if (input.failed || size > module.length - input.position) return 0;
        size_t end = input.position + size;
        if (id == 0) {
            ta_input section = {{module.data + input.position, size}, 0, false};
            ta_bytes name = ta_read_name(&section);
            if (!section.failed && ta_equal(name, ta_text("tinyscript.shadow")) && ta_byte(&section) == 2) {
                uint32_t global = ta_unsigned(&section);
                return section.failed || global == UINT32_MAX ? 0 : global + 1;
            }
        }
        input.position = end;
    }
    return 0;
}

__attribute__((export_name("ta_wasm_host_open"))) uint32_t ta_wasm_host_open(const uint8_t *module, uint32_t length)
{
    /* Split hosts pass WASM; merged hosts pass non-executable TSM metadata. The library validates
     * and prepares declarations directly. These bytes are never compiled by an engine here. */
    ta_tinyscript_status status = ta_tinyscript_program_open(&(ta_tinyscript_program_request){.image = {module, length},
        .allocator = ta_host_allocator}, &ta_host.module, NULL);
    if (status != TA_TINYSCRIPT_OK) return status;
    if (!ta_host.module->engine_image) return TA_TINYSCRIPT_INVALID;
    status = ta_tinyscript_engine_open(&(ta_tinyscript_engine_request){
        .workspace = {ta_host_allocate(NULL, TA_HOST_EXECUTOR_BYTES, 8), TA_HOST_EXECUTOR_BYTES, 0},
        .allocator = ta_host_allocator, .compile_cache_bytes = (size_t)32 << 20,
        .shared = {NULL, ta_host_shared_create, ta_host_shared_open, ta_host_shared_release},
        .host_packet = {NULL, TA_HOST_TRANSPORT_BYTES, 0}, .host_scratch = {NULL, TA_HOST_TRANSPORT_BYTES, 0}},
        &ta_host.executor);
    if (status != TA_TINYSCRIPT_OK) return status;
    status = ta_tinyscript_session_open(&(ta_tinyscript_session_request){.program = ta_host.module,
        .engine = ta_host.executor, .workspace = {ta_host_allocate(NULL, TA_HOST_HEAP_BYTES, 8), TA_HOST_HEAP_BYTES, 0},
        .slot_count = 3}, &ta_host.realm);
    if (status != TA_TINYSCRIPT_OK) return status;
    if (!ta_swap_in(ta_host.realm)) return TA_TINYSCRIPT_LIMIT;
    ta_host.globals = ta_host.executor->session.globals;
    ta_host.executor->external_link = ta_host_linked_open;
    ta_host.executor->external_linked_call = ta_host_linked_call;
    ta_host.executor->external_unlink = ta_host_linked_close;
    for (uint32_t i = 0; i < TA_ALL_INTRINSICS; ++i) ta_host.slots[i] = TA_HOST_NO_SLOT;
    for (uint32_t i = 0; i < TA_LITERAL_FIELDS + 2; ++i) ta_host.literals[i] = TA_HOST_NO_SLOT;
    ta_zero(ta_host.imports, sizeof ta_host.imports);
    const ta_tinyscript_program *loaded = ta_host.module;
    for (uint32_t slot = 0; slot < loaded->import_count; ++slot) {
        uint32_t intrinsic = loaded->imports[slot];
        if (intrinsic == TA_INTRINSIC_SHAPE_LITERAL) {
            uint32_t width = loaded->functions[slot].type->count;
            if (width < TA_LITERAL_FIELDS + 2) ta_host.literals[width] = (uint16_t)slot;
        } else {
            ta_host.slots[intrinsic] = (uint16_t)slot;
        }
    }
    ta_host.shadow_global = ta_host_shadow_global((ta_bytes){module, length});
    if (ta_host.shadow_global) {
        ta_host.shadow_base = ta_host_allocate(NULL, TA_HOST_SHADOW_BYTES, 8);
        if (!ta_host.shadow_base) return TA_TINYSCRIPT_LIMIT;
    }
    ta_host_frame_function();
    ta_host_enter(ta_host.executor);
    return TA_TINYSCRIPT_OK;
}

/* Where the module's tinyscript.globals and tinyscript.call go: entries of this instance's function
 * table (__indirect_function_table), held by these placeholders until the host sets them to the
 * module's functions (the table cannot grow). */
static void ta_host_globals_placeholder(ta_binary64 *globals)
{
    (void)globals;
    ta_host_trap(TA_TINYSCRIPT_INVALID);
}

static bool ta_host_external_resume(ta_tinyscript_engine *state);

static uint32_t ta_host_resume_placeholder(uint32_t function, ta_binary64 *saved)
{
    (void)function;
    (void)saved;
    ta_host_trap(TA_TINYSCRIPT_INVALID);
}

static uint32_t ta_host_builtins_resume_placeholder(uint32_t function, ta_binary64 *saved)
{
    (void)function;
    (void)saved;
    ta_host_trap(TA_TINYSCRIPT_UNSUPPORTED);
}

static void ta_host_builtins_globals_placeholder(ta_binary64 *globals)
{
    (void)globals;
    ta_host_trap(TA_TINYSCRIPT_LIMIT);
}

__attribute__((export_name("ta_wasm_host_builtins_resume_slot"))) uint32_t ta_wasm_host_builtins_resume_slot(void)
{
    return (uint32_t)(uintptr_t)&ta_host_builtins_resume_placeholder;
}

__attribute__((export_name("ta_wasm_host_builtins_globals_slot"))) uint32_t ta_wasm_host_builtins_globals_slot(void)
{
    return (uint32_t)(uintptr_t)&ta_host_builtins_globals_placeholder;
}

__attribute__((export_name("ta_wasm_host_resume_slot"))) uint32_t ta_wasm_host_resume_slot(void)
{
    return (uint32_t)(uintptr_t)&ta_host_resume_placeholder;
}

static uint32_t ta_host_call_placeholder(uint32_t slot, uint64_t *window)
{
    (void)slot;
    (void)window;
    ta_host_trap(TA_TINYSCRIPT_INVALID);
}

/* Where the host puts the module's tinyscript.call, when the module has one. */
__attribute__((export_name("ta_wasm_host_call_slot"))) uint32_t ta_wasm_host_call_slot(void)
{
    return (uint32_t)(uintptr_t)&ta_host_call_placeholder;
}

/* Where the host puts the module's tinyscript.globals. */
__attribute__((export_name("ta_wasm_host_globals_slot"))) uint32_t ta_wasm_host_globals_slot(void)
{
    return (uint32_t)(uintptr_t)&ta_host_globals_placeholder;
}

/* Only collection and binding take this cold path; each intrinsic still tests one target. */
static void ta_host_collection_schedule(ta_tinyscript_engine *state, size_t before, bool collected)
{
    size_t allocated = before > ta_host.collect_used ? before - ta_host.collect_used : 0;
    ta_host.collect_used = state->hot.managed.used;
    ta_host.collect_at = ta_host_collection_limit(&(ta_host_collection_size){
        .used = ta_host.collect_used, .capacity = state->hot.managed.capacity,
        .allocated = allocated, .collected = collected});
    state->drain_heap_limit = ta_host.collect_at;
}

/* The host set the entries: the module's mutable globals are the realm's (state->globals), which
 * tinyscript.globals gives the module, so its code and the run loop read and write one set of
 * bindings (docs/wasm-host.md, globals). */
__attribute__((export_name("ta_wasm_host_bind"))) uint32_t ta_wasm_host_bind(void)
{
    if (!ta_host.executor->session.globals) return TA_TINYSCRIPT_INVALID;
    /* Through the table entry, which holds the module's function now: never a direct call. */
    void (*volatile give)(ta_binary64 *globals) = ta_host_globals_placeholder;
    give(ta_host.executor->session.globals);
    ta_host.resume = ta_host_resume_placeholder;
    const ta_tinyscript_module *builtins = &ta_builtins_module;
    ta_host.builtins = (ta_host_code){.module = builtins, .shadow_global = ta_host_shadow_global(ta_builtins_wasm),
        .globals = ta_host_allocate(NULL, builtins->mutable_globals * sizeof(ta_binary64), 8)};
    if (!ta_host.builtins.globals) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < builtins->global_count; ++i)
        if (builtins->globals[i].slot) ta_host.builtins.globals[builtins->globals[i].slot - 1] = builtins->globals[i].initial;
    void (*volatile give_builtins)(ta_binary64 *) = ta_host_builtins_globals_placeholder;
    give_builtins(ta_host.builtins.globals);
    ta_host.executor->external_resume = ta_host_external_resume;
    ta_host.collect_used = ta_host.executor->hot.managed.used;
    ta_host_collection_schedule(ta_host.executor, ta_host.collect_used, true);
    return TA_TINYSCRIPT_OK;
}

/* A collection with the heap's gap for scratch. A failed attempt does not supply a live-size
 * sample, and backs off instead of retrying at every following intrinsic. */
static void ta_host_collect_paused(ta_tinyscript_engine *state)
{
    size_t before = state->hot.managed.used;
    size_t gap = state->hot.managed.capacity - before;
    ta_tinyscript_collection result;
    bool collected = ta_collect_paused(state, (ta_buffer){state->hot.managed.data + before, gap, 0}, &result);
    ta_host_collection_schedule(state, before, collected);
}

/* The module's mutable globals that may hold a handle (an i64 lane's value, an i32 lane's handle as
 * a number), pushed as roots: the collector roots the globals of only an image with an explicit ABI.
 * False when the stack is full. */
static bool ta_host_push_globals(ta_tinyscript_engine *state)
{
    const ta_tinyscript_program *module = ta_host.module;
    uint32_t shadow_global = ta_host.shadow_global;
    for (uint32_t g = 0; g < module->global_count; ++g) {
        const ta_global *global = &module->globals[g];
        /* The shadow pointer and the globals' address are the module's own, not values. */
        if (!global->slot || (global->type != TA_I64 && global->type != TA_BOOLEAN) || (shadow_global && g + 2 > shadow_global)) continue;
        if (!ta_push_slot(state, ta_host.globals[global->slot - 1])) return false;
    }
    return true;
}

/* Collects between two calls of exports, once the heap reaches its adaptive target:
 * the engine then holds handles only in the module's globals,
 * which go on the stack as roots. A collection moves payloads but keeps each value's handle, so the
 * globals stay as they are. */
static void ta_host_collect(ta_tinyscript_engine *state)
{
    if (state->hot.managed.used < ta_host.collect_at || !state->session.globals) return;
    ta_clear_frames(state);
    state->hot.value_count = 0;
    if (ta_host_push_globals(state)) ta_host_collect_paused(state);
    else ta_host_collection_schedule(state, state->hot.managed.used, false);
    state->hot.value_count = 0;
}

/* The shadow pointer's slot in the module's globals: an i32, which the module's code reads and
 * writes as such (not as a number), in the slot's low four bytes. */
static uint32_t *ta_host_shadow_slot(void)
{
    const ta_tinyscript_module *module = ta_host.active ? ta_host.active->module : ta_host.module;
    uint32_t global = ta_host.active ? ta_host.active->shadow_global : ta_host.shadow_global;
    ta_binary64 *globals = ta_host.active ? ta_host.active->globals : ta_host.globals;
    /* The interpreter may already have changed session.module while entering a bridge. The live
     * engine's shadow pointer still belongs to active's globals, not the target module's. */
    return global ? (uint32_t *)(void *)&globals[module->globals[global - 1].slot - 1] : NULL;
}

/* The module's frames start at the region's base: before each call of an export, whose run has no
 * frame of the module below it. */
static void ta_host_shadow_reset(ta_tinyscript_engine *state)
{
    uint32_t *slot = ta_host_shadow_slot();
    if (slot) {
        *slot = (uint32_t)(uintptr_t)ta_host.shadow_base;
        slot[1] = TA_HOST_ENGINE_BUDGET;
    }
    state->host_roots = NULL;
    state->host_root_count = 0;
}

/* Collects at an intrinsic's entry, its operands on the run loop's stack, once the heap has grown to
 * the next collection's size: the module's frames below have written their references to the
 * shadow stack up to its pointer, and the module's globals are roots too. */
static __attribute__((noinline, cold)) void ta_host_poll_collect(ta_tinyscript_engine *state)
{
    uint32_t *slot = ta_host_shadow_slot();
    if (!slot) return;
    bool stressed = ta_host.stress && ++ta_host.stress_count % ta_host.stress == 0;
    if (state->hot.managed.used < ta_host.collect_at && !stressed) return;
    uint32_t count = state->hot.value_count;
    if (!ta_host_push_globals(state)) {
        state->hot.value_count = count;
        ta_host_collection_schedule(state, state->hot.managed.used, false);
        return;
    }
    uintptr_t base = (uintptr_t)ta_host.shadow_base, top = *slot;
    if (top >= base && top <= base + TA_HOST_SHADOW_BYTES) {
        state->host_roots = (const uint64_t *)(const void *)ta_host.shadow_base;
        state->host_root_count = (top - base) / 8;
    }
    ta_host_collect_paused(state);
    state->host_roots = NULL;
    state->host_root_count = 0;
    state->hot.value_count = count;
}

/* The test of every intrinsic's entry, the collection itself out of line. */
static inline void ta_host_poll(ta_tinyscript_engine *state)
{
    if (__builtin_expect(state->hot.managed.used >= ta_host.collect_at || ta_host.stress, 0)) ta_host_poll_collect(state);
}

/* Collect at every count-th intrinsic call (0: only as the heap grows), to test the shadow stack. */
__attribute__((export_name("ta_wasm_host_stress"))) void ta_wasm_host_stress(uint32_t count)
{
    ta_host.stress = count;
    ta_host.stress_count = 0;
}

/* Ready for the engine's call of an export: the run before it left nothing behind. */
__attribute__((export_name("ta_wasm_host_enter"))) void ta_wasm_host_enter(void)
{
    ta_tinyscript_engine *state = ta_host_state();
    ta_host.draining = false; /* After a trap out of a drain or a callback, no run is left inside. */
    ta_host.external_depth = 0;
    ta_host_collect(state);
    ta_host_shadow_reset(state);
    ta_host_enter(state);
}

/* -- Intrinsics ----------------------------------------------------------------------------------- */

typedef struct {
    uint32_t intrinsic, width; /* width: the import's parameter count, for a literal's slot. */
    const ta_binary64 *operands;
    uint32_t count;
    bool returns; /* The intrinsic leaves a result. */
} ta_host_call;

static _Noreturn void ta_host_trap(uint32_t status)
{
    ta_host.status = status;
    __builtin_trap();
}

/* Back to the innermost host frame, before a throw to the engine: an export's call starts over
 * (ta_host_enter); a native's call of a module function keeps the frames beneath its host frame,
 * whose run goes on once the throw reaches tinyscript.call (ta_host_external_call). */
static void ta_host_unwind(ta_tinyscript_engine *state)
{
    if (ta_host.home == 0) {
        ta_host_enter(state);
        return;
    }
    ta_cut_frames(state, ta_host.home + 1);
    ta_frame_at(state, ta_host.home)->position = TA_CONTINUATION_RETURNED;
    state->hot.value_count = ta_host.base;
    state->hot.status = TA_TINYSCRIPT_YIELD;
}

/* A run the intrinsic stopped: a thrown value leaves as tinyscript.exception; anything else traps,
 * with its status for the host. */
static _Noreturn void ta_host_stopped(ta_tinyscript_engine *state)
{
    uint32_t status = state->hot.status;
    ta_host.reason = status == TA_TINYSCRIPT_UNSUPPORTED ? state->session.effect.message : (ta_bytes){0};
    if (status == TA_TINYSCRIPT_THROWN) {
        uint64_t bits = state->session.result_bits;
        ta_host_unwind(state);
        ta_wasm_throw(bits, ta_host.stack);
    }
    ta_host_trap(status);
}

/* A nested run stops at this explicit host boundary without trapping or popping it. The unwinder
 * catches an outstanding request here, leaving its thrown value for ta_host_settle to forward. */
static void ta_host_frame_function(void)
{
    ta_host.frame_type = (ta_type){.count = 0, .result = TA_DYNAMIC};
    ta_host.frame = (ta_prepared_function){.type = &ta_host.frame_type, .continuation = TA_CONTINUATION_HOST};
}

/* A host request or notification the run stopped at, for the host to answer (tinyscript_host.service,
 * which the host gives the runtime's instance): the frame's bytes, and room for the reply's. */
typedef struct {
    const uint8_t *message;
    uint32_t length;
    uint8_t *reply;
    uint32_t capacity;
    uint32_t reply_length; /* The host's reply frame, or 0 for a notification. */
} ta_host_service;

__attribute__((import_module("tinyscript_host"), import_name("service"))) void ta_host_serve(ta_host_service *service);

enum { TA_HOST_REPLY_BYTES = 64 * 1024 };

/* Answers the request or notification the run stopped at; the next run goes on from it. */
static void ta_host_answer(ta_tinyscript_engine *state)
{
    static uint8_t reply[TA_HOST_REPLY_BYTES];
    uint32_t status = state->hot.status;
    /* WAITING keeps the compiled caller and the jobs driver live. An empty service input asks
     * for the next asynchronous reply, without re-entering WASM from the host callback. */
    ta_bytes message = status == TA_TINYSCRIPT_WAITING ? (ta_bytes){0} : state->session.effect.message;
    ta_host_service service = {message.data, (uint32_t)message.length, reply, sizeof reply, 0};
    ta_host_serve(&service);
    if (!service.reply_length) {
        if (status == TA_TINYSCRIPT_NOTIFY) return;
        ta_host_trap(status == TA_TINYSCRIPT_WAITING ? TA_TINYSCRIPT_WAITING : TA_TINYSCRIPT_INVALID);
    }
    /* An async request also stops on NOTIFY. Its host may already have an answer, but reply
     * refuses a paused notification. Queue the answer at a safe point, then let ta_notified
     * finish the native's return as usual; queued jobs still run only after the current call. */
    if (status == TA_TINYSCRIPT_NOTIFY) state->hot.status = TA_TINYSCRIPT_YIELD;
    if (service.reply_length > sizeof reply ||
        ta_tinyscript_reply(ta_host.realm, (ta_bytes){reply, service.reply_length}) != TA_TINYSCRIPT_OK)
        ta_host_trap(TA_TINYSCRIPT_INVALID);
    if (status == TA_TINYSCRIPT_NOTIFY) state->hot.status = status;
    state->session.collect_below = 0;
}

/* The error an intrinsic left pending, thrown as the run loop throws it (ta_dispatch_error,
 * src/interpreter.c): a value a native threw as it is, any other kind as a new error of the kind. A
 * native that paused within its steps is left to the next run, and a promise job taken goes on there. */
static bool ta_host_raise(ta_tinyscript_engine *state)
{
    unsigned kind = state->hot.pending_error;
    if (kind == TA_ERROR_PAUSED) return false;
    state->hot.pending_error = 0;
    if (kind == TA_ERROR_JOB_TAKE) return ta_promise_next(state, true);
    if (kind == TA_ERROR_THROW_VALUE) {
        ta_binary64 thrown = state->hot.values[--state->hot.value_count];
        state->hot.status = TA_TINYSCRIPT_YIELD;
        return ta_throw_value(state, thrown);
    }
    if (!ta_ascii_value(state, ta_text(state->hot.error_message))) return false;
    ta_binary64 message = state->hot.values[--state->hot.value_count];
    if (!ta_push(state, kind) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    ta_binary64 value = ta_pack_value(TA_RECORD, ta_pop(state));
    state->hot.status = TA_TINYSCRIPT_YIELD;
    return ta_throw_value(state, value);
}

/* An intrinsic's call from the engine: the host frame, then its operands, then the intrinsic. A
 * guest frame it starts (a getter, a coercion, a callback a driver calls) runs on the runtime's own
 * run loop until it returns to the host frame (docs/wasm-host.md, nested runs), and so does what
 * follows a host request the host answered. The host frame keeps its returned or threw state
 * until ta_host_settle consumes the outcome; reaching it never executes a guest instruction. */
static ta_binary64 ta_host_settle(const ta_host_call *call, bool ok);

static ta_binary64 ta_host_run(const ta_host_call *call)
{
    ta_tinyscript_engine *state = ta_host.executor;
    state->session.collect_below = 0;
    uint32_t slot = call->intrinsic == TA_INTRINSIC_SHAPE_LITERAL ?
        (call->width < TA_LITERAL_FIELDS + 2 ? ta_host.literals[call->width] : TA_HOST_NO_SLOT) : ta_host.slots[call->intrinsic];
    if (state->session.module->linked || state->session.module == &ta_builtins_module) {
        const ta_tinyscript_module *module = state->session.module;
        ta_host_import *cached = &ta_host.imports[call->intrinsic];
        if (cached->module == module && module->functions[cached->slot].type->count == call->count) {
            slot = cached->slot;
        } else {
            slot = TA_HOST_NO_SLOT;
            for (uint32_t i = 0; i < module->import_count; ++i) {
                uint32_t intrinsic = module->imports[i];
                if (intrinsic == TA_INTRINSIC_LINKED_FUNCTION) intrinsic = TA_INTRINSIC_CLOSURE_NEW;
                if (intrinsic == TA_INTRINSIC_LINKED_CALL_FRAME) intrinsic = module->functions[i].name_offset;
                if (intrinsic == call->intrinsic && module->functions[i].type->count == call->count) { slot = i; break; }
            }
            if (slot != TA_HOST_NO_SLOT) *cached = (ta_host_import){module, slot};
        }
    }
    if (slot == TA_HOST_NO_SLOT) ta_host_trap(TA_TINYSCRIPT_INVALID);
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_push_slot(state, call->operands[i])) ta_host_stopped(state);
    ta_host_poll(state);
    bool ok = ta_step_intrinsic(state, slot);
    ta_frame *home = ta_frame_at(state, ta_host.home);
    if (__builtin_expect(ok && state->session.frame_count == ta_host.home + 1 && home->position == TA_CONTINUATION_RETURNED, 1)) {
        ta_binary64 result = call->returns ? state->hot.values[state->hot.value_count - 1] : (ta_binary64){0};
        state->hot.value_count = ta_host.base;
        return result;
    }
    return ta_host_settle(call, ok);
}

/* Frame imports already carry their physical width. Do not rediscover it
 * through the module's single intrinsic slot: a module can import both the
 * ordinary window and compact windows. Linked images retain their existing
 * bridge, which restores the owning program and realm before forwarding. */
static ta_binary64 ta_host_native(const ta_host_call *call)
{
    ta_tinyscript_engine *state = ta_host.executor;
    if (state->session.module->linked || state->session.module == &ta_builtins_module)
        return ta_host_run(call);
    state->session.collect_below = 0;
    for (uint32_t index = 0; index < call->count; ++index)
        if (!ta_push_slot(state, call->operands[index])) ta_host_stopped(state);
    ta_host_poll(state);
    bool ok = ta_call_native(state, (ta_native_frame){.width = call->count - 3u, .counted = true, .held = true});
    ta_frame *home = ta_frame_at(state, ta_host.home);
    if (__builtin_expect(ok && state->session.frame_count == ta_host.home + 1 && home->position == TA_CONTINUATION_RETURNED, 1)) {
        ta_binary64 result = state->hot.values[state->hot.value_count - 1];
        state->hot.value_count = ta_host.base;
        return result;
    }
    return ta_host_settle(call, ok);
}

/* shape_literal/N: the literal's record, made from its descriptor and field values without the run
 * loop's import lookup and dispatch (ta_step_intrinsic); a limit or trap settles as ta_host_run's. */
static ta_binary64 ta_host_literal(const ta_host_call *call)
{
    ta_tinyscript_engine *state = ta_host.executor;
    state->session.collect_below = 0;
    for (uint32_t i = 0; i < call->count; ++i)
        if (!ta_push_slot(state, call->operands[i])) ta_host_stopped(state);
    ta_host_poll(state);
    bool ok = ta_construct_literal(state, call->count - 1);
    if (__builtin_expect(ok && state->session.frame_count == ta_host.home + 1, 1)) {
        ta_binary64 result = state->hot.values[state->hot.value_count - 1];
        state->hot.value_count = ta_host.base;
        return result;
    }
    return ta_host_settle(call, ok);
}

/* What an intrinsic left (a guest frame it started, a thrown value, a host request), run on the
 * runtime's run loop until it returns to the host frame. */
static ta_binary64 ta_host_settle(const ta_host_call *call, bool ok)
{
    ta_tinyscript_engine *state = ta_host.executor;
    uint32_t depth = ta_host.home;
    if (!ok && state->hot.pending_error) ok = ta_host_raise(state);
    uint32_t position;
    for (;;) {
        if (state->session.frame_count <= depth) ta_host_trap(200 + state->hot.status);
        bool at_home = state->session.frame_count == depth + 1;
        ta_frame *home = ta_frame_at(state, depth);
        if (at_home && (ok || (state->hot.status == TA_TINYSCRIPT_YIELD && !state->hot.pending_error))) {
            position = home->position;
            if (position == TA_CONTINUATION_RETURNED || position == TA_CONTINUATION_THREW) break;
        }
        /* A run ends YIELD when a native paused within its steps: the next run finishes it. */
        if (!ok && state->hot.status != TA_TINYSCRIPT_YIELD) {
            if (state->hot.status != TA_TINYSCRIPT_NOTIFY && state->hot.status != TA_TINYSCRIPT_EFFECT &&
                state->hot.status != TA_TINYSCRIPT_WAITING) ta_host_stopped(state);
            ta_host_answer(state);
        }
        ta_tinyscript_step outcome;
        ta_executor_run(state, UINT64_MAX / 2, &outcome);
        ok = false;
    }
    ta_frame_at(state, depth)->position = TA_CONTINUATION_RETURNED;
    if (position == TA_CONTINUATION_THREW) {
        uint64_t thrown = state->thrown.bits;
        ta_host_unwind(state);
        ta_wasm_throw(thrown, ta_host.stack);
    }
    ta_binary64 result = call->returns ? state->hot.values[state->hot.value_count - 1] : (ta_binary64){0};
    state->hot.value_count = ta_host.base;
    return result;
}

/* Establish the instance and its runtime-owned globals before publishing dynamic callables. */
static bool ta_host_linked_open(ta_tinyscript_executor *state, const ta_tinyscript_module *module, ta_bytes image)
{
    ta_host_code *code = ta_host_allocate(NULL, sizeof *code, 8);
    if (!code) return false;
    *code = (ta_host_code){.module = module, .shadow_global = ta_host_shadow_global(image)};
    size_t size = ((size_t)module->mutable_globals + 1) * sizeof(ta_binary64);
    code->globals = ta_host_allocate(NULL, size, 8);
    if (!code->globals) { ta_host_release(NULL, code, sizeof *code); return false; }
    ta_zero(code->globals, size);
    if (!ta_host_link_code(&(ta_host_link_request){image, module, code->globals})) {
        ta_host_release(NULL, code->globals, size);
        ta_host_release(NULL, code, sizeof *code);
        return ta_unsupported(state, "the host could not link dynamically compiled WebAssembly");
    }
    code->next = ta_host.linked;
    ta_host.linked = code;
    return true;
}

static void ta_host_linked_close(ta_tinyscript_executor *state, const ta_tinyscript_module *module)
{
    (void)state;
    ta_host_code **at = &ta_host.linked;
    while (*at && (*at)->module != module) at = &(*at)->next;
    if (!*at) return;
    ta_host_code *code = *at;
    *at = code->next;
    for (uint32_t i = 0; i < TA_ALL_INTRINSICS; ++i)
        if (ta_host.imports[i].module == module) ta_host.imports[i].module = NULL;
    (void)ta_host_link_code(&(ta_host_link_request){.module = module});
    ta_host_release(NULL, code->globals, ((size_t)module->mutable_globals + 1) * sizeof(ta_binary64));
    ta_host_release(NULL, code, sizeof *code);
}

/* Every engine entry borrows the active engine's shadow top and restores the target's old top on
 * return. Interpreter bridges may already name the target module; active still names the engine
 * holding the caller's live roots. The shared region belongs to the runtime; linked globals live
 * until unlink, and primary globals belong to its session. session.globals stays paired with
 * session.program for namespace reads, eval bindings and collection: each engine already has its
 * own globals through tinyscript.globals. The entry itself lives on the C stack. */
typedef struct {
    const ta_tinyscript_module *module;
    ta_host_code *code;
    uint32_t *shadow_slot;
    uint32_t shadow, limit, depth, home, base, stack, values, continuation, fresh;
} ta_host_entry;

static bool ta_host_code_enter(ta_tinyscript_engine *state, ta_host_code *code, ta_host_entry *entry)
{
    *entry = (ta_host_entry){.module = state->session.module,
        .code = ta_host.active, .depth = state->session.frame_count, .home = ta_host.home,
        .base = ta_host.base, .stack = ta_host.stack, .values = state->hot.value_count,
        .continuation = ta_host.active_continuation, .fresh = ta_host.fresh_continuation};
    ta_frame *frame = ta_push_frame(state, ta_host.frame.frame_width);
    if (!frame) return false;
    *frame = (ta_frame){.function = &ta_host.frame, .position = TA_CONTINUATION_RETURNED, .value_base = entry->values,
        .locals = frame->locals, .segment_end = frame->segment_end};
    uint32_t *source = ta_host_shadow_slot();
    uint32_t shadow = source && !(ta_host.draining && !ta_host.external_depth) ? *source :
        (uint32_t)(uintptr_t)ta_host.shadow_base;
    ta_host.active = code;
    state->session.module = code ? code->module : ta_host.module;
    entry->shadow_slot = ta_host_shadow_slot();
    entry->shadow = entry->shadow_slot ? *entry->shadow_slot : 0;
    entry->limit = entry->shadow_slot ? entry->shadow_slot[1] : 0;
    if (entry->shadow_slot) {
        *entry->shadow_slot = shadow;
        entry->shadow_slot[1] = ta_host.draining && !ta_host.external_depth ? TA_HOST_ENGINE_BUDGET : 0;
    }
    ta_host.home = entry->depth;
    ta_host.base = entry->values;
    ta_host.stack = ta_wasm_stack_pointer();
    ++ta_host.external_depth;
    return true;
}

static void ta_host_code_leave(ta_tinyscript_engine *state, const ta_host_entry *entry)
{
    --ta_host.external_depth;
    ta_cut_frames(state, entry->depth);
    state->hot.value_count = entry->values;
    if (entry->shadow_slot) {
        *entry->shadow_slot = entry->shadow;
        entry->shadow_slot[1] = entry->limit;
    }
    ta_host.active = entry->code;
    state->session.module = entry->module;
    ta_host.home = entry->home;
    ta_host.base = entry->base;
    ta_host.stack = entry->stack;
    ta_host.active_continuation = entry->continuation;
    ta_host.fresh_continuation = entry->fresh;
    state->hot.status = TA_TINYSCRIPT_YIELD;
}

/* The bridge beneath this call still handles completion and restores the realm/module. The
 * guest body itself always runs in its engine instance, including after its creator returned. */
static bool ta_host_linked_call(ta_tinyscript_executor *state, uint32_t function)
{
    ta_host_code *code = ta_host.linked;
    while (code && code->module != state->session.module) code = code->next;
    if (!code || function >= code->module->function_count) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    return ta_start_frame(state, &code->module->functions[function]);
}

/* The existing generator/promise protocols own completion handling and the traced saved record.
 * Only executing the body differs: its position is a compiled state, not a bytecode address. */
static bool ta_host_continuation_step(ta_tinyscript_engine *state, ta_frame *frame)
{
    uint32_t operation = (uint32_t)frame->locals[TA_SUSPEND_OPERATION].bits;
    ta_binary64 value = frame->locals[TA_SUSPEND_VALUE];
    if (operation != TA_INTRINSIC_GENERATOR_START && operation != TA_INTRINSIC_ASYNC_START &&
        !ta_push(state, (double)(int32_t)frame->generator)) return false;
    if (!ta_push_slot(state, value)) return false;
    uint32_t slot = operation < TA_ALL_INTRINSICS ? ta_host.slots[operation] : TA_HOST_NO_SLOT;
    if (state->session.module->linked || state->session.module == &ta_builtins_module) {
        slot = TA_HOST_NO_SLOT;
        for (uint32_t i = 0; i < state->session.module->import_count; ++i)
            if (state->session.module->imports[i] == operation) { slot = i; break; }
    }
    return slot != TA_HOST_NO_SLOT ? ta_step_intrinsic(state, slot) : ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
}

typedef struct { uint32_t intrinsic; const ta_binary64 *arguments; ta_binary64 result; } ta_host_fast_read;

/* This probe runs with the shadow range temporarily withdrawn, before saving
 * scheduler locals. It must not allocate, collect, throw or call guest code,
 * even on a miss. In particular ta_read_field can resolve a built-in getter;
 * raw lookup instead leaves both built-in and guest accessors to the driver. */
static bool ta_host_continuation_read(ta_tinyscript_engine *state, ta_host_fast_read *call)
{
    const ta_binary64 *arguments = call->arguments;
    ta_binary64 receiver, name;
    switch (call->intrinsic) {
        case TA_INTRINSIC_SHAPE_READ: case TA_INTRINSIC_VALUE_READ_FIELD:
            receiver = arguments[0];
            name = ta_pack_value(TA_STRING, (int32_t)arguments[1].number);
            break;
        case TA_INTRINSIC_OBJECT_READ_FIELD:
            receiver = ta_pack_value(TA_RECORD, (int32_t)arguments[0].number);
            name = ta_pack_value(TA_STRING, (int32_t)arguments[1].number);
            break;
        case TA_INTRINSIC_ARRAY_READ:
            receiver = ta_pack_value(TA_ARRAY, arguments[0].number);
            name = ta_pack_value(TA_NUMBER, arguments[1].number);
            break;
        case TA_INTRINSIC_PROPERTY_READ: receiver = arguments[0]; name = arguments[1]; break;
        default: return false;
    }
    uint8_t kind = ta_tag_kind(receiver.bits), key_kind = ta_tag_kind(name.bits);
    if (kind != TA_RECORD && kind != TA_ARRAY) return false;
    if (key_kind != TA_NUMBER && key_kind != TA_STRING) return false;
    /* Valid strings and numbers need no ToPropertyKey conversion or allocation.
     * Validate before ta_property_key, whose invalid-reference path sets errors. */
    ta_string_view text;
    if (key_kind == TA_STRING && !ta_string_view_at(state, ta_unpack_scalar(name), &text)) return false;
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    uint64_t value = ta_tag_prefix(TA_VOID);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
        if (!array) return false;
        if (key.type == TA_STRING && !array->sparse && !array->prototype.bits) {
            int32_t field = (int32_t)name.bits;
            uint32_t slot = ta_array_cache_index(field);
            const ta_hot_state *hot = ta_hot_view(state);
            if ((field >= 0 || field < TA_ERROR_NAME_REFERENCE) &&
                hot->array_fields[slot].epoch == hot->field_epoch && hot->array_fields[slot].name == field &&
                ta_tag_kind(hot->array_fields[slot].value) == TA_NATIVE) {
                call->result.bits = hot->array_fields[slot].value;
                return true;
            }
        }
        /* Own length, dense indices, holes and sparse data share the ordinary
         * lookup; a Proxy/namespace/typed exotic on the chain returns ACCESSOR. */
        (void)ta_array_lookup(state, (ta_array_key){array, &key}, &value);
    } else {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(receiver));
        if (!record || (ta_typed_indices(record) && ta_numeric_key(&key))) return false;
        const uint64_t *field = call->intrinsic == TA_INTRINSIC_SHAPE_READ ?
            ta_guarded_own_slot(record, (uint32_t)(int32_t)arguments[2].number, (int32_t)name.bits) : NULL;
        if (field) { call->result.bits = *field; return true; }
        (void)ta_record_lookup(state, (ta_record_key){record, &key}, &value);
    }
    if (ta_tag_kind(value) == 0 || ta_tag_kind(value) == TA_ACCESSOR) return false;
    call->result.bits = value;
    return true;
}

/* Saved bodies only, after their live lanes have been copied into the scheduler frame. A miss
 * leaves the write to the driver. Never collect here: its poll must run with the operands rooted
 * and the engine activation returned. The fixed heap has no allocator callback, and ordinary
 * record helpers neither collect nor call guest code (builtin.h's allocation contract).
 *
 * Check the chain explicitly as well as using ta_record_write_plain: Proxy [[Set]] and native
 * accessors such as Iterator.prototype.constructor must not be bypassed by its plain arm.
 * Extensible, unbranded session records exclude exotic writes and the language-error branch of
 * ta_put_data_field. A failed allocation is terminal LIMIT, not a miss: layout/table construction
 * may already have started, so replaying the operation would be wrong. */
static bool ta_host_continuation_write(ta_tinyscript_engine *state, ta_record_write *write)
{
    if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error || state->hot.importing_data ||
        state->hot.managed.spill || ta_host.stress || state->hot.managed.used >= ta_host.collect_at ||
        state->hot.managed.capacity - state->hot.managed.used < state->session.collect_below ||
        ta_tag_kind(write->receiver.bits) != TA_RECORD || ta_tag_kind(write->name.bits) != TA_STRING) return false;
    uint32_t reference = (uint32_t)write->receiver.bits;
    if (!reference || reference > state->hot.object_count) return false;
    const ta_object *object = ta_object_at(state, reference, TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand) return false;
    const ta_record *record = object->value.ordinary.record;
    if (record->indices || record->nonextensible || record->builtin_namespace) return false;
    ta_key key;
    if (!ta_property_key(state, write->name, &key)) ta_host_stopped(state);
    uint64_t raw;
    if (ta_chain_lookup(state, (ta_key_query){write->receiver, &key}, &raw) &&
        (ta_tag_kind(raw) == TA_ACCESSOR || raw == ta_proxy_on_chain())) return false;
    if (!ta_record_write_plain(state, write)) ta_host_stopped(state);
    return write->done;
}

static bool ta_host_compiled_waiting(uint32_t operation)
{
    return operation == TA_SUSPEND_CALL || operation == TA_SUSPEND_INDIRECT ||
        operation == TA_SUSPEND_TAIL_CALL || operation == TA_SUSPEND_TAIL_INDIRECT ||
        operation == TA_SUSPEND_DISPATCH || operation == TA_SUSPEND_TAIL_DISPATCH;
}

__attribute__((export_name("continuation"))) int64_t ta_wasm_host_continuation(uint32_t operation, ta_binary64 *saved, int64_t bits)
{
    ta_tinyscript_engine *state = ta_host.executor;
    ta_frame *active = ta_host.active_continuation && ta_host.active_continuation <= state->session.frame_count ?
        ta_frame_at(state, ta_host.active_continuation - 1) : NULL;
    if (operation == TA_SUSPEND_FRAME) return (int64_t)(uintptr_t)(active ? active->locals : saved);
    const ta_tinyscript_module *module = ta_host.active ? ta_host.active->module : ta_host.module;
    uint32_t index = (uint32_t)saved[TA_SUSPEND_FUNCTION].bits, width = (uint32_t)saved[TA_SUSPEND_WIDTH].bits;
    if (index < module->import_count || index >= module->function_count ||
        width < TA_SUSPEND_HEADER || width > TA_MAX_LOCALS) ta_host_trap(TA_TINYSCRIPT_INVALID);
    const ta_prepared_function *function = &module->functions[index];
    if (function->continuation != TA_CONTINUATION_COMPILED || width != function->frame_width)
        ta_host_trap(TA_TINYSCRIPT_INVALID);
    /* An acyclic ordinary engine caller may enter a saved callee synchronously.
     * It owns a fresh frame above its host boundary, not the caller's locals. */
    bool initial = operation == TA_SUSPEND_ENTER && active && active->function == function &&
        ta_host.fresh_continuation == ta_host.active_continuation;
    if (initial) ta_host.fresh_continuation = 0;
    bool enter = operation == TA_SUSPEND_ENTER && !initial;
    /* The explicit tail marker survives an ordinary engine tail chain. Replace
     * its scheduler record beneath the zero-width engine boundary, preserving
     * completion wrappers but never retaining the caller's guest activation. */
    bool tail_enter = operation == TA_SUSPEND_ENTER && active &&
        active->function->continuation == TA_CONTINUATION_COMPILED &&
        active->locals[TA_SUSPEND_OPERATION].bits == TA_SUSPEND_ENGINE_TAIL;
    if (operation == TA_SUSPEND_ENGINE_TAIL) {
        if (!active || active->function != function) ta_host_trap(TA_TINYSCRIPT_INVALID);
        /* The caller has no live continuation. Its tail arguments become the
         * target's shadow roots before any intrinsic can collect; copying the
         * abandoned caller's operands into the scheduler serves no reader. */
        active->locals[TA_SUSPEND_OPERATION].bits = operation;
        uint32_t *slot = ta_host_shadow_slot();
        if (slot) slot[1] = 0; /* A raw tail chain must not mistake this owner's frame for a fresh entry. */
        return 0;
    }
    if (tail_enter && active->function->frame_width == width) {
        active->function = function;
        enter = false;
    }
    bool transfer = tail_enter && active->function != function;
    if (transfer) {
        if (state->session.frame_count != ta_host.active_continuation + 1 ||
            ta_frame_top(state)->function != &ta_host.frame) ta_host_trap(TA_TINYSCRIPT_INVALID);
        ta_frame previous = *active, boundary = *ta_frame_top(state);
        (void)ta_pop_frame(state);
        (void)ta_pop_frame(state);
        active = ta_push_frame(state, width);
        if (!active) {
            *ta_frame_at(state, state->session.frame_count++) = previous;
            *ta_frame_at(state, state->session.frame_count++) = boundary;
            state->local_top = boundary.locals;
            state->local_end = boundary.segment_end;
            if (state->hot.pending_error) (void)ta_host_raise(state);
            ta_host_stopped(state);
        }
        previous.function = function;
        previous.locals = active->locals;
        previous.segment_end = active->segment_end;
        *active = previous;
        boundary.locals = state->local_top;
        boundary.segment_end = state->local_end;
        *ta_frame_at(state, state->session.frame_count++) = boundary;
        enter = false;
    }
    ta_frame *frame = enter ? ta_push_frame(state, width) : active;
    if (!frame) {
        if (state->hot.pending_error) (void)ta_host_raise(state);
        ta_host_stopped(state);
    }
    if (enter) {
        *frame = (ta_frame){.function = function, .value_base = state->hot.value_count,
            .locals = frame->locals, .segment_end = frame->segment_end};
    }
    if (frame->function != function || frame->function->frame_width != width) ta_host_trap(TA_TINYSCRIPT_INVALID);
    const ta_binary64 *assignment = NULL;
    if (operation == TA_SUSPEND_CALL || operation == TA_SUSPEND_TAIL_CALL) {
        uint32_t target = (uint32_t)saved[TA_SUSPEND_TARGET].bits;
        uint32_t count = (uint32_t)saved[TA_SUSPEND_COUNT].bits;
        uint32_t arguments = (uint32_t)saved[TA_SUSPEND_ARGUMENTS].bits;
        if (target >= module->function_count || count != module->functions[target].type->count ||
            arguments > width || count > width - arguments) ta_host_trap(TA_TINYSCRIPT_INVALID);
        if (target < module->import_count) {
            ta_host_fast_read read = {.intrinsic = module->imports[target], .arguments = saved + arguments};
            if (ta_host_continuation_read(state, &read)) {
                /* The body continues in its shadow frame, not from scheduler
                 * locals. Retire any old ENGINE_TAIL marker nevertheless: the
                 * resume adapter must not mistake this hit for a tail return.
                 * The next miss, suspend, return or engine tail installs its own
                 * state. Neither allocation nor exception dispatch occurs here. */
                frame->position = TA_CONTINUATION_RETURNED;
                frame->locals[TA_SUSPEND_OPERATION].bits = operation;
                saved[TA_SUSPEND_COMPLETION].bits = TA_SUSPEND_NORMAL;
                return (int64_t)read.result.bits;
            }
            if (module->imports[target] == TA_INTRINSIC_PROPERTY_WRITE && count == 3 &&
                state->session.module == module && state->session.frame_count == ta_host.active_continuation + 1 &&
                ta_frame_top(state)->function == &ta_host.frame) assignment = frame->locals + arguments;
        }
    }
    __builtin_memmove(frame->locals, saved, width * sizeof *saved);
    frame->position = operation >= TA_SUSPEND_ENTER ? TA_CONTINUATION_RETURNED : (uint32_t)saved[TA_SUSPEND_POSITION].bits;
    frame->locals[TA_SUSPEND_OPERATION].bits = operation;
    frame->locals[TA_SUSPEND_VALUE].bits = (uint64_t)bits;
    if (assignment) {
        ta_record_write write = {.receiver = assignment[0], .name = assignment[1], .value = assignment[2]};
        if (ta_host_continuation_write(state, &write)) {
            saved[TA_SUSPEND_COMPLETION].bits = TA_SUSPEND_NORMAL;
            return (int64_t)write.value.bits;
        }
    }
    if (tail_enter) saved[TA_SUSPEND_COMPLETION].bits = TA_SUSPEND_TAIL_ENTERED;
    /* Even generator/async creation returns to the driver before starting another activation. */
    if (!enter) return 0;
    uint32_t *slot = ta_host_shadow_slot();
    uint32_t limit = slot ? slot[1] : 0;
    if (slot) slot[1] = 0;
    ta_binary64 result = ta_host_settle(&(ta_host_call){.returns = function->type->result != TA_VOID}, true);
    if (slot) slot[1] = limit;
    return (int64_t)result.bits;
}

/* Calls are started only after the compiled caller has returned to the dispatcher. Natives,
 * coercions and callbacks use their existing run-loop continuations; guest bodies use the engine. */
static bool ta_host_compiled_call(ta_tinyscript_engine *state, ta_frame *frame)
{
    const ta_tinyscript_module *module = state->session.module;
    uint32_t operation = (uint32_t)frame->locals[TA_SUSPEND_OPERATION].bits;
    bool tail = operation == TA_SUSPEND_TAIL_CALL || operation == TA_SUSPEND_TAIL_INDIRECT ||
        operation == TA_SUSPEND_TAIL_DISPATCH;
    bool compact = operation == TA_SUSPEND_DISPATCH || operation == TA_SUSPEND_TAIL_DISPATCH;
    uint32_t target = (uint32_t)frame->locals[TA_SUSPEND_TARGET].bits;
    uint32_t count = (uint32_t)frame->locals[TA_SUSPEND_COUNT].bits;
    uint32_t arguments = (uint32_t)frame->locals[TA_SUSPEND_ARGUMENTS].bits;
    if (arguments > frame->function->frame_width || count > frame->function->frame_width - arguments)
        return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    if (operation == TA_SUSPEND_INDIRECT || operation == TA_SUSPEND_TAIL_INDIRECT) {
        if (!module->table_count || target >= module->tables[0].length || !module->tables[0].slots[target])
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        target = module->tables[0].slots[target] - 1;
        if (target >= module->function_count || !module->type_count) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
        const ta_type *actual = module->functions[target].type, *expected = &module->types[0];
        if (actual->result != expected->result ||
            !ta_equal((ta_bytes){actual->arguments, actual->count}, (ta_bytes){expected->arguments, expected->count}))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (target >= module->function_count)
        return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    if (compact) {
        if (!module->dispatch_bypass || target + 1u != module->dispatch || count < 3u ||
            count >= module->functions[target].type->count)
            return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    } else if (count != module->functions[target].type->count)
        return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    for (uint32_t argument = 0; argument < count; ++argument)
        if (!ta_push_slot(state, frame->locals[arguments + argument])) return false;
    ta_host_poll(state);
    /* A generator or trap retains its one completion wrapper; ordinary tail
     * edges discard the caller before allocating any callee locals. Arguments
     * are already rooted on the value stack, independent of that storage. */
    if (tail && !frame->generator && frame->return_mode == TA_RETURN_PLAIN && !frame->truth_result &&
        state->session.frame_count != state->session.initializing) (void)ta_pop_frame(state);
    /* Reuse the validated native/guest dispatcher only after leaving the engine.
     * A real guest still gets its normal recursion-limited frame. Bound values,
     * proxies and hooked natives retain the generated dispatcher's fallback. */
    if (module->dispatch_bypass && target + 1u == module->dispatch)
        return ta_call_dispatch(state, target, count);
    if (target >= module->import_count) return ta_start_frame(state, &module->functions[target]);
    uint32_t intrinsic = module->imports[target];
    /* Match the engine import's RegExp ABI: descriptors enter regexp_new unsigned, and a
     * runtime-owned RegExp uses runtime exec rather than the compiled image's DFA tables. */
    if (intrinsic == TA_INTRINSIC_REGEXP_NEW) {
        ta_binary64 *descriptor = &state->hot.values[state->hot.value_count - 1];
        descriptor->number = (uint32_t)(int64_t)descriptor->number;
    }
    bool ok = ta_step_intrinsic(state, target);
    if (ok && intrinsic == TA_INTRINSIC_REGEXP_DESCRIPTOR) state->hot.values[state->hot.value_count - 1].number = 0;
    return ok;
}

static bool ta_host_external_resume(ta_tinyscript_engine *state)
{
    ta_frame *frame = ta_frame_top(state);
    ta_host_code *code = state->session.module == &ta_builtins_module ? &ta_host.builtins : ta_host.linked;
    while (code && code->module != state->session.module) code = code->next;
    const ta_tinyscript_module *module = code ? code->module : ta_host.module;
    uintptr_t address = (uintptr_t)frame->function, first = (uintptr_t)module->functions;
    if (state->session.module != module || address < first ||
        address - first >= module->function_count * sizeof *frame->function) return false;
    uint32_t index = (uint32_t)(frame->function - module->functions);
    bool compiled = frame->function->continuation == TA_CONTINUATION_COMPILED;
    bool suspended = compiled && frame->generator != 0;
    if (!compiled && !module->engine_image) return false;
    uint32_t operation = compiled && frame->position ? (uint32_t)frame->locals[TA_SUSPEND_OPERATION].bits : 0;
    bool waiting = ta_host_compiled_waiting(operation);
    if (waiting) {
        bool threw = frame->position == TA_CONTINUATION_THREW;
        frame->locals[TA_SUSPEND_INPUT] = threw || frame->locals[TA_SUSPEND_RESULT].bits ? ta_pop_slot(state) : (ta_binary64){0};
        frame->locals[TA_SUSPEND_COMPLETION].bits = threw ? TA_SUSPEND_THROWN : TA_SUSPEND_NORMAL;
    } else if (suspended) {
        bool start = frame->locals[TA_SUSPEND_OPERATION].bits == TA_INTRINSIC_GENERATOR_START ||
            frame->locals[TA_SUSPEND_OPERATION].bits == TA_INTRINSIC_ASYNC_START;
        ta_binary64 input = ta_pop_slot(state);
        frame->locals[TA_SUSPEND_INPUT] = start ? (ta_binary64){.bits = (uint32_t)(int32_t)input.number} : input;
        frame->locals[TA_SUSPEND_KIND].bits = start ? TA_TINYSCRIPT_NEXT : state->session.resume_kind;
        frame->locals[TA_SUSPEND_OPERATION].bits = 0;
    } else if (!compiled || frame->position == 0) index |= (uint32_t)TA_SUSPEND_INVOKE;
    ta_host_entry entry;
    if (!ta_host_code_enter(state, code, &entry)) return true;
    ta_host.active_continuation = compiled ? entry.depth : 0;
    ta_host.fresh_continuation = compiled && frame->position == 0 ? entry.depth : 0;
    uint32_t thrown;
    if (code == &ta_host.builtins) {
        uint32_t (*volatile resume)(uint32_t, ta_binary64 *) = ta_host_builtins_resume_placeholder;
        thrown = resume(index, frame->locals);
    } else thrown = code ? ta_host_execute_code(&(ta_host_execute_request){module, UINT32_MAX - 1, frame->locals, index}) :
        ta_host.resume(index, frame->locals);
    ta_host_code_leave(state, &entry);
    frame = ta_frame_top(state);
    if (thrown) {
        ta_binary64 value = frame->locals[TA_SUSPEND_VALUE];
        ta_generator_record *generator = ta_generator_at(state, (double)(int32_t)frame->generator);
        if (generator) {
            generator->state = TA_GENERATOR_COMPLETED;
            generator->frame = NULL;
            if (frame->return_mode == TA_RETURN_GENERATOR_VALUE) generator->flags |= TA_GEN_THREW;
        }
        const ta_frame *left = ta_pop_frame(state);
        state->hot.value_count = left->value_base;
        (void)ta_throw_value(state, value);
    } else if (compiled) {
        operation = (uint32_t)frame->locals[TA_SUSPEND_OPERATION].bits;
        if (ta_host_compiled_waiting(operation)) (void)ta_host_compiled_call(state, frame);
        else if (operation == TA_SUSPEND_RETURN || operation == TA_SUSPEND_ENGINE_TAIL) {
            if (frame->function->type->result == TA_VOID || ta_push_slot(state, frame->locals[TA_SUSPEND_VALUE]))
                (void)ta_leave_frame(state);
        } else if (operation != TA_SUSPEND_ENTER) (void)ta_host_continuation_step(state, frame);
    } else {
        if (frame->function->type->result == TA_VOID || ta_push_slot(state, frame->locals[0]))
            (void)ta_leave_frame(state);
    }
    return true;
}

/* The value an export returned, which the host keeps across the drains after it (a promise it waits
 * on): the realm's slot roots it, until the next value kept. */
__attribute__((export_name("ta_wasm_host_keep"))) void ta_wasm_host_keep(int64_t bits)
{
    ta_host_state()->session.slots[0].bits = (uint64_t)bits;
}

/* Host setup between engine calls. Slots root the result (0), global name (1), and main's
 * arguments (2), including while an export or a queued job allocates. */
__attribute__((export_name("ta_wasm_host_write_slot"))) uint32_t ta_wasm_host_write_slot(uint32_t slot, const uint8_t *bytes, uint32_t length)
{
    ta_tinyscript_engine *state = ta_host_state();
    ta_clear_frames(state);
    state->hot.status = TA_TINYSCRIPT_DONE;
    ta_tinyscript_status status = ta_tinyscript_write_cbor_slot(ta_host.realm, slot, (ta_bytes){bytes, length});
    if (status == TA_TINYSCRIPT_OK && slot == 2) {
        ta_tinyscript_cbor_reader reader;
        ta_tinyscript_cbor_item item;
        ta_tinyscript_cbor_reader_init(&reader, (ta_bytes){bytes, length});
        status = ta_tinyscript_cbor_read(&reader, &item);
        if (status == TA_TINYSCRIPT_OK && item.kind != TA_TINYSCRIPT_CBOR_ARRAY) status = TA_TINYSCRIPT_INVALID;
        uint32_t count = status == TA_TINYSCRIPT_OK ? item.count : 0;
        ta_bytes *parts = NULL;
        if (count > SIZE_MAX / sizeof *parts) status = TA_TINYSCRIPT_LIMIT;
        else if (count && !(parts = ta_host_allocate(NULL, (size_t)count * sizeof *parts, 8))) status = TA_TINYSCRIPT_LIMIT;
        for (uint32_t index = 0; status == TA_TINYSCRIPT_OK && index < count; ++index) {
            status = ta_tinyscript_cbor_read(&reader, &item);
            if (status == TA_TINYSCRIPT_OK && item.kind != TA_TINYSCRIPT_CBOR_TEXT) status = TA_TINYSCRIPT_INVALID;
            if (status == TA_TINYSCRIPT_OK) parts[index] = item.bytes;
        }
        if (status == TA_TINYSCRIPT_OK) {
            state->session.cli_arguments = (ta_wire_join){parts, count};
            if (count) state->session.input = parts[0];
        } else ta_host_release(NULL, parts, (size_t)count * sizeof *parts);
    }
    ta_host_enter(state);
    return status;
}

/* The compiler chooses main's carrier: packed for dynamic, scalar for a typed string array. */
__attribute__((export_name("ta_wasm_host_argument"))) int64_t ta_wasm_host_argument(uint32_t packed)
{
    ta_binary64 value = ta_host_state()->session.slots[2];
    return (int64_t)(packed ? value.bits : (ta_binary64){.number = ta_unpack_scalar(value)}.bits);
}

__attribute__((export_name("ta_wasm_host_bind_global"))) uint32_t ta_wasm_host_bind_global(void)
{
    ta_tinyscript_engine *state = ta_host_state();
    ta_clear_frames(state);
    state->hot.status = TA_TINYSCRIPT_DONE;
    ta_tinyscript_status status = ta_tinyscript_bind_global(ta_host.realm, 1, 0);
    ta_host_enter(state);
    return status;
}

/* After an export's call returned to the host: the promise jobs it queued, run as the run loop runs
 * them when an export's frame ends (ta_promise_drain), with the jobs driver as the only frame. A
 * job's uncaught throw is the call's, as it is for tinyscript run. Once the heap has grown to
 * the next collection's size (drain_heap_limit), the driver ends with the rest of the jobs queued:
 * then no frame of the module is on the stack, so the heap collects there as it does between two
 * calls of exports (ta_host_collect), and the driver starts again. */
__attribute__((export_name("ta_wasm_host_drain"))) void ta_wasm_host_drain(void)
{
    ta_tinyscript_engine *state = ta_host_state();
    ta_host.draining = true;
    ta_host.external_depth = 0;
    while (state->session.promise_jobs) {
        ta_host_collect(state);
        /* A collection that could not run leaves the jobs to run on without one. */
        if (state->drain_heap_limit && state->hot.managed.used >= state->drain_heap_limit) state->drain_heap_limit = 0;
        ta_clear_frames(state);
        state->hot.value_count = 0;
        state->session.result_type = TA_DYNAMIC;
        state->hot.status = TA_TINYSCRIPT_YIELD;
        if (!ta_promise_drain(state, &(ta_promise_outcome){.value = ta_pack_value(TA_VOID, 0)})) ta_host_stopped(state);
        for (;;) {
            ta_tinyscript_step outcome;
            ta_executor_run(state, UINT64_MAX / 2, &outcome);
            uint32_t status = state->hot.status;
            if (status == TA_TINYSCRIPT_DONE) break;
            if (status == TA_TINYSCRIPT_NOTIFY || status == TA_TINYSCRIPT_EFFECT || status == TA_TINYSCRIPT_WAITING) ta_host_answer(state);
            else if (status != TA_TINYSCRIPT_YIELD) ta_host_stopped(state);
        }
    }
    ta_host.draining = false;
    ta_host_enter(state);
}

/* The operand of each lane: i64 lanes are a value's bits; f64 and i32 lanes are numbers. */
static ta_binary64 ta_host_i64(int64_t value) { return (ta_binary64){.bits = (uint64_t)value}; }
static ta_binary64 ta_host_f64(double value) { return (ta_binary64){.number = value}; }
static ta_binary64 ta_host_i32(int32_t value) { return (ta_binary64){.number = value}; }
static int64_t ta_host_to_i64(ta_binary64 value) { return (int64_t)value.bits; }
static double ta_host_to_f64(ta_binary64 value) { return value.number; }
/* An i32 result may be a number of either sign's range (a RegExp's descriptor sets bit 31): its low
 * 32 bits, as the register code's ta_integer_bits would mean but without the saturating conversion. */
static int32_t ta_host_to_i32(ta_binary64 value) { return (int32_t)(uint32_t)(int64_t)value.number; }

#include "wasm-runtime-exports.inc"

/* -- Direct intrinsics ---------------------------------------------------------------------------- */

/* The hottest intrinsics, each with a fast path that needs no run loop: no operand stack, no
 * dispatch, no frame. Anything else falls back to the general form (generate.c's ta_direct). */

__attribute__((export_name("number_remainder"))) double ta_direct_number_remainder(double dividend, double divisor)
{
    return ta_number_remainder(dividend, divisor);
}

__attribute__((export_name("value_number"))) int64_t ta_direct_value_number(double number)
{
    return (int64_t)ta_pack_value(TA_NUMBER, number).bits;
}

/* value ?? fallback. */
__attribute__((export_name("value_default"))) int64_t ta_direct_value_default(int64_t value, int64_t fallback)
{
    return (uint64_t)value == ta_tag_prefix(TA_VOID) || (uint64_t)value == ta_tag_prefix(TA_NULL) ? fallback : value;
}

__attribute__((export_name("value_add"))) int64_t ta_direct_value_add(int64_t left, int64_t right)
{
    ta_binary64 a = {.bits = (uint64_t)left}, b = {.bits = (uint64_t)right};
    if (ta_tag_kind(a.bits) == TA_NUMBER && ta_tag_kind(b.bits) == TA_NUMBER)
        return (int64_t)ta_pack_value(TA_NUMBER, a.number + b.number).bits;
    return ta_general_value_add(left, right);
}

/* Numeric ++/-- needs no coercion. Step zero is ToNumeric for a postfix result and must keep -0. */
__attribute__((export_name("value_update"))) int64_t ta_direct_value_update(int64_t value, int32_t step)
{
    ta_binary64 operand = {.bits = (uint64_t)value};
    if (ta_tag_kind(operand.bits) != TA_NUMBER || step < -1 || step > 1) return ta_general_value_update(value, step);
    return step ? (int64_t)ta_pack_value(TA_NUMBER, operand.number + step).bits : value;
}

__attribute__((export_name("value_relational"))) int32_t ta_direct_value_relational(int64_t left, int64_t right, int32_t operation)
{
    ta_binary64 a = {.bits = (uint64_t)left}, b = {.bits = (uint64_t)right};
    if (ta_tag_kind(a.bits) != TA_NUMBER || ta_tag_kind(b.bits) != TA_NUMBER) return ta_general_value_relational(left, right, operation);
    switch (operation) {
        case TA_OP_F64_LT: return a.number < b.number;
        case TA_OP_F64_LE: return a.number <= b.number;
        case TA_OP_F64_GT: return a.number > b.number;
        case TA_OP_F64_GE: return a.number >= b.number;
        default: return ta_general_value_relational(left, right, operation);
    }
}

/* A cell holding an initialized binding (an uninitialized one throws, in the general form). */
static ta_object *ta_direct_cell(int32_t cell)
{
    ta_object *object = ta_cell_at(ta_host.executor, cell);
    return object && object->value.cell != ta_tag_prefix(0) ? object : NULL;
}

__attribute__((export_name("cell_read"))) int64_t ta_direct_cell_read(int32_t cell)
{
    const ta_object *object = ta_direct_cell(cell);
    return object ? (int64_t)object->value.cell : ta_general_cell_read(cell);
}

__attribute__((export_name("cell_write"))) void ta_direct_cell_write(int32_t cell, int64_t value)
{
    ta_object *object = ta_direct_cell(cell);
    if (object) object->value.cell = (uint64_t)value;
    else ta_general_cell_write(cell, value);
}

__attribute__((export_name("closure_cell"))) int32_t ta_direct_closure_cell(int64_t function, int32_t index)
{
    ta_binary64 value = {.bits = (uint64_t)function};
    const ta_closure *closure = ta_tag_kind(value.bits) == TA_FUNCTION ? ta_closure_at(ta_host.executor, ta_unpack_scalar(value)) : NULL;
    if (closure && index >= 0 && (uint32_t)index < closure->count) return (int32_t)closure->cells[index];
    return ta_general_closure_cell(function, index);
}

/* A global's own value while no program has written the global object (the general form reads a
 * patched one, or traps on an id the image cannot name). */
__attribute__((export_name("read_intrinsic_binding"))) int64_t ta_direct_read_intrinsic_binding(int32_t id)
{
    if (id > 0 && id < TA_NATIVE_COUNT && !ta_hot_view(ta_host.executor)->builtins_patched)
        return (int64_t)ta_pack_value(TA_NATIVE, id).bits;
    return ta_general_read_intrinsic_binding(id);
}

/* Number(x), Boolean(x), String(x) or BigInt(x) of a value of that type is the value. */
__attribute__((export_name("call_unary"))) int64_t ta_direct_call_unary(int64_t target, int64_t argument)
{
    if (ta_identity_conversion((ta_binary64){.bits = (uint64_t)target}, (ta_binary64){.bits = (uint64_t)argument})) return argument;
    return ta_general_call_unary(target, argument);
}

/* A dense, ordinary array's inherited field (lines.push, lines.map): the run loop's cache of them
 * (array_fields, valid until a prototype changes: field_epoch), read and filled as the bytecode
 * fills it, with a built-in found while no getter or Proxy can answer. */
static __attribute__((noinline)) int64_t ta_host_array_field(int64_t receiver, int32_t name)
{
    ta_tinyscript_engine *state = ta_host.executor;
    uint32_t slot = ta_array_cache_index(name);
    ta_hot_state *hot = ta_hot(state);
    if (hot->array_fields[slot].epoch == hot->field_epoch && hot->array_fields[slot].name == name &&
        hot->array_fields[slot].value != UINT64_MAX)
        return (int64_t)hot->array_fields[slot].value;
    int64_t result = ta_general_value_read_field(receiver, name);
    hot = ta_hot(state);
    if (ta_tag_kind((uint64_t)result) == TA_NATIVE && !hot->has_proxies && !ta_has_guest_accessors(state)) {
        hot->array_fields[slot].epoch = hot->field_epoch;
        hot->array_fields[slot].name = name;
        hot->array_fields[slot].value = (uint64_t)result;
    }
    return result;
}

/* A record's own or inherited data field (an accessor, or any other receiver, takes the general
 * form, which runs the getter or converts the receiver). */
__attribute__((export_name("value_read_field"))) int64_t ta_direct_value_read_field(int64_t receiver, int32_t name)
{
    ta_binary64 value = {.bits = (uint64_t)receiver};
    if (ta_tag_kind(value.bits) == TA_RECORD) {
        ta_field_read read = {.name = name, .object = (uint32_t)value.bits};
        if (ta_read_field(ta_host.executor, &read) && ta_tag_kind(read.value) != TA_ACCESSOR &&
            read.value != ta_proxy_on_chain()) return (int64_t)read.value;
    } else if (ta_tag_kind(value.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(ta_host.executor, ta_unpack_scalar(value));
        /* An array's length is a data property no definition can replace. */
        if (array && name == TA_FIELD_LENGTH) return (int64_t)ta_pack_value(TA_NUMBER, (double)array->length).bits;
        if (array && !array->sparse && array->prototype.bits == 0 && (name >= 0 || name < TA_ERROR_NAME_REFERENCE))
            return ta_host_array_field(receiver, name);
    }
    return ta_general_value_read_field(receiver, name);
}

/* An array's element while no getter is defined anywhere (ta_array_element reads holes through the
 * prototypes, which then hold data only). */
__attribute__((export_name("array_read"))) int64_t ta_direct_array_read(int32_t reference, double index)
{
    ta_tinyscript_engine *state = ta_host.executor;
    const ta_array *array = state->hot.has_guest_accessors ? NULL : ta_array_at(state, reference);
    return array ? (int64_t)ta_array_element(state, array, index) : ta_general_array_read(reference, index);
}

/* An array handle's own length, as the register code's ARRAY_LENGTH. */
__attribute__((export_name("array_length"))) double ta_direct_array_length(int32_t reference)
{
    const ta_array *array = ta_array_at(ta_host.executor, reference);
    return array ? array->length : ta_general_array_length(reference);
}

/* An element of a dense array at an index it holds, or one past its end within its capacity, while
 * no getter, setter or read-only index is defined anywhere (the register code's ARRAY_WRITE); any
 * other write takes the general form. */
__attribute__((export_name("array_write"))) int64_t ta_direct_array_write(int32_t reference, double index, int64_t value)
{
    ta_tinyscript_engine *state = ta_host.executor;
    const ta_array *existing = state->hot.has_guest_accessors || state->hot.has_read_only_index ? NULL : ta_array_at(state, reference);
    ta_array *array = existing && !existing->sparse && index >= 0 && (double)(uint32_t)index == index ?
        ta_writable_array(state, existing, (uint32_t)reference) : NULL;
    if (!array) return ta_general_array_write(reference, index, value);
    uint32_t position = (uint32_t)index;
    if (position < array->count) {
        array->values[position] = (uint64_t)value;
        return value;
    }
    if (position == array->count && position < array->capacity && array->length == position &&
        !array->nonextensible && !array->length_read_only && !array->has_own_accessors) {
        array->values[position] = (uint64_t)value;
        array->count = ++array->length;
        return value;
    }
    return ta_general_array_write(reference, index, value);
}

/* A field at the slot the compiler expected for the record's shape (the general form looks it up
 * by name, or converts another receiver). */
__attribute__((export_name("shape_read"))) int64_t ta_direct_shape_read(int64_t receiver, int32_t name, int32_t slot)
{
    ta_binary64 value = {.bits = (uint64_t)receiver};
    if (ta_tag_kind(value.bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(ta_host.executor, (uint32_t)value.bits);
        const uint64_t *field = record ? ta_guarded_own_slot(record, (uint32_t)slot, name) : NULL;
        if (field) return (int64_t)*field;
    }
    return ta_general_shape_read(receiver, name, slot);
}

/* receiver[name] = value on an ordinary record that nothing can intercept (ta_record_write_plain); any other
 * write takes the general form. */
__attribute__((export_name("property_write"))) int64_t ta_direct_property_write(int64_t receiver, int64_t name, int64_t value)
{
    ta_tinyscript_engine *state = ta_host.executor;
    state->session.collect_below = 0;
    ta_record_write write = {{.bits = (uint64_t)receiver}, {.bits = (uint64_t)name}, {.bits = (uint64_t)value}, false};
    bool ok = ta_record_write_plain(state, &write);
    if (__builtin_expect(ok && write.done, 1)) return value;
    if (ok) return ta_general_property_write(receiver, name, value);
    const ta_binary64 operands[] = {write.receiver, write.name, write.value};
    return ta_host_to_i64(ta_host_settle(&(ta_host_call){TA_INTRINSIC_PROPERTY_WRITE, 0, operands, 3, true}, false));
}

/* A RegExp's automaton: none, always. The search protocol's DFA would read the descriptor and its
 * tables at image addresses, which name the prepared module's data, not this instance's memory
 * that the module shares, so the protocol dispatches the built-in exec instead, which runs here.
 * Any other receiver takes the general form, which throws the TypeError. */
__attribute__((export_name("regexp_descriptor"))) int32_t ta_direct_regexp_descriptor(int64_t receiver)
{
    ta_binary64 value = {.bits = (uint64_t)receiver};
    const ta_object *entry = ta_tag_kind(value.bits) == TA_RECORD ?
        ta_object_at(ta_host.executor, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
    if (entry && entry->kind == TA_OBJECT_RECORD && entry->value.ordinary.regexp) return 0;
    return ta_general_regexp_descriptor(receiver);
}

/* A RegExp for a descriptor, which the runtime reads as an unsigned number: one made at run time
 * sets bit 31, which the general form's signed i32 lane would turn negative. */
__attribute__((export_name("regexp_new"))) int32_t ta_direct_regexp_new(int32_t descriptor)
{
    const ta_binary64 operands[] = {{.number = (uint32_t)descriptor}};
    return ta_host_to_i32(ta_host_run(&(ta_host_call){TA_INTRINSIC_REGEXP_NEW, 0, operands, 1, true}));
}

/* A value's truth: a number's, a boolean's, undefined's and null's, and an object's (always true,
 * once its handle names one). A string or a bigint takes the general form. */
__attribute__((export_name("value_truth"))) int32_t ta_direct_value_truth(int64_t value)
{
    ta_binary64 word = {.bits = (uint64_t)value};
    uint8_t kind = ta_tag_kind(word.bits);
    if (kind == TA_NUMBER) return word.number != 0 && word.number == word.number;
    double scalar = ta_unpack_scalar(word);
    if (kind == TA_BOOLEAN && (scalar == 0 || scalar == 1)) return scalar != 0;
    if ((kind == TA_VOID || kind == TA_NULL) && scalar == 0) return 0;
    if (kind != TA_STRING && kind != TA_BIGINT && ta_identity_valid(ta_host.executor, kind, scalar)) return 1;
    return ta_general_value_truth(value);
}

/* Strict equality of two values of different types, of two numbers, booleans, undefineds or nulls,
 * and of two strings (by their units); any other pair takes the general form. */
__attribute__((export_name("value_equal"))) int32_t ta_direct_value_equal(int64_t left, int64_t right)
{
    ta_binary64 a = {.bits = (uint64_t)left}, b = {.bits = (uint64_t)right};
    uint8_t kind = ta_tag_kind(a.bits);
    if (kind != ta_tag_kind(b.bits)) return 0;
    if (kind == TA_NUMBER) return a.number == b.number;
    if (kind == TA_BOOLEAN || kind == TA_VOID || kind == TA_NULL) {
        double x = ta_unpack_scalar(a), y = ta_unpack_scalar(b);
        if (kind == TA_BOOLEAN ? (x == 0 || x == 1) && (y == 0 || y == 1) : x == 0 && y == 0) return x == y;
    }
    if (kind == TA_STRING) {
        /* Program literals need only their checked UTF-16 views, not the heap and shared-name
         * reference dispatch. Keep both bounds checks even when the references are identical. */
        uint32_t first_reference = (uint32_t)a.bits, second_reference = (uint32_t)b.bits;
        if (first_reference < TA_LINKED_BASE && second_reference < TA_LINKED_BASE) {
            ta_bytes first, second;
            ta_bytes data = ta_host.executor->session.program->data;
            if (ta_literal_utf16_at(data, first_reference, &first) && ta_literal_utf16_at(data, second_reference, &second))
                return ta_equal(first, second);
            return ta_general_value_equal(left, right);
        }
        ta_string_view x, y;
        if (ta_string_view_at(ta_host.executor, ta_unpack_scalar(a), &x) && ta_string_view_at(ta_host.executor, ta_unpack_scalar(b), &y))
            return ta_equal(x.units, y.units);
    }
    return ta_general_value_equal(left, right);
}

/* typeof: its name's string, by the value's type. */
__attribute__((export_name("value_typeof"))) int32_t ta_direct_value_typeof(int64_t value)
{
    unsigned name = ta_type_name(ta_tag_kind((uint64_t)value));
    return name == TA_NAME_COUNT ? ta_general_value_typeof(value) : TA_NAME_REFERENCE + (int32_t)name;
}

/* A new cell holding value: its handle, made as the general form makes it, with the value on the run
 * loop's stack while a collection may run (ta_host_poll). */
__attribute__((export_name("cell_new"))) int32_t ta_direct_cell_new(int64_t value)
{
    ta_tinyscript_engine *state = ta_host.executor;
    uint32_t count = state->hot.value_count;
    if (!ta_push_slot(state, (ta_binary64){.bits = (uint64_t)value})) {
        state->hot.value_count = count;
        return ta_general_cell_new(value);
    }
    ta_host_poll(state);
    uint64_t held = ta_pop_slot(state).bits;
    if (ta_store_object(state, (ta_object){.kind = TA_OBJECT_CELL, .value.cell = held}))
        return ta_host_to_i32((ta_binary64){.number = ta_pop(state)});
    state->hot.value_count = count;
    state->hot.status = TA_TINYSCRIPT_YIELD;
    return ta_general_cell_new(value);
}

/* A let or const binding's first write, to its uninitialized cell. */
__attribute__((export_name("cell_init"))) void ta_direct_cell_init(int32_t cell, int64_t value)
{
    ta_object *object = ta_cell_at(ta_host.executor, cell);
    if (object && object->value.cell == ta_tag_prefix(0)) object->value.cell = (uint64_t)value;
    else ta_general_cell_init(cell, value);
}

/* A module binding's TDZ flag, set: nothing to do (unset, the general form throws). */
__attribute__((export_name("module_initialized"))) void ta_direct_module_initialized(int32_t flag)
{
    if (!flag) ta_general_module_initialized(flag);
}

__attribute__((export_name("string_equal"))) int32_t ta_direct_string_equal(int32_t left, int32_t right)
{
    ta_string_view x, y;
    if (ta_string_view_at(ta_host.executor, left, &x) && ta_string_view_at(ta_host.executor, right, &y))
        return left == right || ta_equal(x.units, y.units);
    return ta_general_string_equal(left, right);
}

/* The table slot of a program's function: what a call through the dispatch then calls. A built-in's
 * is the native dispatcher's, slot 1. */
__attribute__((export_name("dispatch_slot"))) int32_t ta_direct_dispatch_slot(int64_t callee)
{
    ta_binary64 value = {.bits = (uint64_t)callee};
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_FUNCTION) {
        uint32_t target = ta_function_target(ta_host.executor, ta_unpack_scalar(value));
        if (target) return (int32_t)target;
    } else if (kind == TA_NATIVE && (uint32_t)value.bits > 0 && (uint32_t)value.bits < TA_NATIVE_COUNT) {
        return 1;
    }
    return ta_general_dispatch_slot(callee);
}

/* instanceof's @@hasInstance of a built-in constructor while the realm's built-ins are as they
 * began: none of its own, and Function.prototype's, which no program can replace, is the ordinary
 * one, so the answer is undefined (OrdinaryHasInstance). */
__attribute__((export_name("instance_method"))) int64_t ta_direct_instance_method(int64_t constructor)
{
    ta_binary64 value = {.bits = (uint64_t)constructor};
    uint32_t id = (uint32_t)value.bits;
    if (ta_tag_kind(value.bits) == TA_NATIVE && id > 0 && id < TA_NATIVE_COUNT && ta_constructor_slots[id] &&
        !ta_hot_view(ta_host.executor)->builtins_patched)
        return (int64_t)ta_pack_value(TA_VOID, 0).bits;
    return ta_general_instance_method(constructor);
}

/* OrdinaryHasInstance of a value that is no object: false, once the constructor is callable. */
__attribute__((export_name("ordinary_instance"))) int32_t ta_direct_ordinary_instance(int64_t candidate, int64_t constructor)
{
    uint8_t kind = ta_tag_kind((uint64_t)constructor);
    if ((kind == TA_NATIVE || kind == TA_FUNCTION) && !ta_object_type(ta_tag_kind((uint64_t)candidate))) return 0;
    return ta_general_ordinary_instance(candidate, constructor);
}

/* -- Results -------------------------------------------------------------------------------------- */

/* A value the module returned, as CBOR (the host reads it at ta_wasm_host_result_bytes, for
 * ta_wasm_host_result_length bytes); a status otherwise. */
__attribute__((export_name("ta_wasm_host_result"))) uint32_t ta_wasm_host_result(int64_t bits)
{
    ta_tinyscript_engine *state = ta_host_state();
    state->session.result_bits = (uint64_t)bits;
    state->session.result_type = TA_DYNAMIC;
    state->session.effect = (ta_tinyscript_step){.has_result = 1};
    state->hot.status = TA_TINYSCRIPT_DONE;
    ta_tinyscript_status status;
    size_t size = 4096;
    do {
        ta_host_release(NULL, ta_host.output.data, ta_host.output.capacity);
        ta_host.output = (ta_buffer){ta_host_allocate(NULL, size, 8), size, 0};
        status = ta_host.output.data ? ta_tinyscript_read_result_cbor(ta_host.realm, &ta_host.output) : TA_TINYSCRIPT_LIMIT;
        if (status == TA_TINYSCRIPT_LIMIT && ta_host.output.length > size) size = ta_host.output.length;
        else size *= 2;
    } while (status == TA_TINYSCRIPT_LIMIT && size <= ((size_t)1 << 30));
    ta_host_enter(state);
    return status;
}

__attribute__((export_name("ta_wasm_host_result_bytes"))) const uint8_t *ta_wasm_host_result_bytes(void)
{
    return ta_host.output.data;
}

__attribute__((export_name("ta_wasm_host_result_length"))) uint32_t ta_wasm_host_result_length(void)
{
    return (uint32_t)ta_host.output.length;
}

/* The type of an export's result (TA_DYNAMIC, TA_NUMBER, TA_STRING, ...), from which the host boxes
 * what the engine returns (ta_wasm_host_box); TA_VOID for no result or no such export. */
__attribute__((export_name("ta_wasm_host_export_result"))) uint32_t ta_wasm_host_export_result(const uint8_t *name, uint32_t length)
{
    const ta_prepared_function *function = ta_find_export(ta_host.module, (ta_bytes){name, length});
    if (!function) return TA_VOID;
    return function->source_signature ? function->source_signature[0] : function->type->result;
}

/* A result in an f64 or i32 lane of the given type, as a value. */
__attribute__((export_name("ta_wasm_host_box"))) int64_t ta_wasm_host_box(uint32_t type, double number)
{
    if (type == TA_F32) type = TA_NUMBER;
    return (int64_t)ta_pack_value((uint8_t)type, number).bits;
}

/* A thrown value as the text an uncaught exception reports (String(value): "TypeError: message"),
 * as ta_wasm_host_result gives a value; a status when its conversion would run guest code or fails. */
__attribute__((export_name("ta_wasm_host_describe"))) uint32_t ta_wasm_host_describe(int64_t bits)
{
    ta_tinyscript_engine *state = ta_host_state();
    uint32_t depth = state->session.frame_count, base = state->hot.value_count;
    if (!ta_value_string(state, (ta_binary64){.bits = (uint64_t)bits}) || state->session.frame_count != depth) {
        ta_host_enter(state);
        return TA_TINYSCRIPT_UNSUPPORTED;
    }
    ta_binary64 text = ta_pack_value(TA_STRING, ta_pop(state));
    state->hot.value_count = base;
    return ta_wasm_host_result((int64_t)text.bits);
}

/* -- Host protocol between calls -------------------------------------------------------------------- */

/* An async request's reply ([2, id, value] or [3, id, error]), which the host gives once its work
 * finished, between two calls of exports: the job that settles the request's promise is queued, and
 * runs at the host's next ta_wasm_host_drain. A status: INVALID for an id not in flight. */
__attribute__((export_name("ta_wasm_host_reply"))) uint32_t ta_wasm_host_reply(const uint8_t *frame, uint32_t length)
{
    ta_tinyscript_engine *state = ta_host_state();
    ta_tinyscript_status status = ta_tinyscript_reply(ta_host.realm, (ta_bytes){frame, length});
    ta_host_enter(state);
    return status;
}

static ta_binary64 ta_host_settlement;

/* The state of a promise an export returned (TA_TINYSCRIPT_PROMISE_PENDING, FULFILLED or REJECTED),
 * or 3 for a value that is no promise. A fulfilled promise's value and a rejected one's reason are at
 * ta_wasm_host_settled_value, as bits the host reads as it reads a result. */
__attribute__((export_name("ta_wasm_host_settled"))) uint32_t ta_wasm_host_settled(int64_t bits)
{
    ta_promise_settlement settlement;
    if (!ta_promise_settled_state(ta_host_state(), (ta_binary64){.bits = (uint64_t)bits}, &settlement)) return 3;
    ta_host_settlement = settlement.result;
    return settlement.state;
}

__attribute__((export_name("ta_wasm_host_settled_value"))) int64_t ta_wasm_host_settled_value(void)
{
    return (int64_t)ta_host_settlement.bits;
}

/* A string field of a thrown object (its name or message, found on it or its prototypes) as UTF-16LE;
 * empty for a primitive or a field that is no string. */
static ta_bytes ta_host_error_field(const ta_tinyscript_engine *state, ta_binary64 thrown, int32_t field)
{
    ta_key key = ta_fixed_key(field);
    ta_binary64 value;
    ta_string_view view;
    if (ta_tag_kind(thrown.bits) != TA_RECORD || !ta_chain_lookup(state, (ta_key_query){thrown, &key}, &value.bits)) return (ta_bytes){0};
    if (ta_tag_kind(value.bits) == TA_ACCESSOR) ta_exception_field(state, thrown, &value); /* A DOMException's. */
    if (ta_tag_kind(value.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(value), &view)) return (ta_bytes){0};
    return view.units;
}

/* A thrown value's name byte length (4 bytes little endian), then its name and message as UTF-16LE
 * at ta_wasm_host_result_bytes, without running guest code: when ta_wasm_host_describe cannot. */
__attribute__((export_name("ta_wasm_host_error"))) uint32_t ta_wasm_host_error(int64_t bits)
{
    const ta_tinyscript_engine *state = ta_host_state();
    ta_binary64 thrown = {.bits = (uint64_t)bits};
    ta_bytes name = ta_host_error_field(state, thrown, TA_FIELD_NAME), message = ta_host_error_field(state, thrown, TA_FIELD_MESSAGE);
    size_t size = 4 + name.length + message.length;
    ta_host_release(NULL, ta_host.output.data, ta_host.output.capacity);
    ta_host.output = (ta_buffer){ta_host_allocate(NULL, size, 8), size, size};
    if (!ta_host.output.data) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < 4; ++i) ta_host.output.data[i] = (uint8_t)(name.length >> (8 * i));
    __builtin_memmove(ta_host.output.data + 4, name.data, name.length);
    __builtin_memmove(ta_host.output.data + 4 + name.length, message.data, message.length);
    return TA_TINYSCRIPT_OK;
}
