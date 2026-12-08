/* Private runtime interface: prepared modules, invocations and frames, and the functions only the
 * run loop and the heap share. The interface built-ins use, and the helpers everything inlines, are
 * builtin.h's; built-ins never include this header. */
#ifndef TA_TINYSCRIPT_RUNTIME_H
#define TA_TINYSCRIPT_RUNTIME_H

#include "builtin.h"
#include "heap.h"
#include "builtins-bc.h"

enum {
    TA_CONTROL_DEPTH = 256,
    /* Guest frames: the first ones inline in the executor; deeper ones in chunks from its allocator,
     * up to its frame limit (a guest call takes two frames: its generic entry's and its body's). */
    TA_FRAME_INLINE = 128,
    TA_FRAME_CHUNK = 128,
    TA_FRAME_DEFAULT_LIMIT = 20002,
    /* The frames below an error's maker kept for its uncaught report (ta_error_site). */
    TA_ERROR_SITE_FRAMES = 3,
    /* A frame's locals (ta_frame.locals): in the executor's inline segment of TA_LOCAL_INLINE slots,
     * then in segments of TA_LOCAL_CHUNK from its allocator; a frame never spans two. */
    TA_LOCAL_INLINE = 2048,
    TA_LOCAL_CHUNK = 4096,
    TA_VALUE_HEADROOM = 256, /* Value slots a call leaves free: a RangeError past them. */
    TA_FAST_REGISTERS = 64,
    TA_REGEXP_WORDS = 8192,
};
static const uint32_t TA_NO_TARGET = UINT32_MAX;

typedef struct {
    ta_bytes bytes;
    size_t position;
    bool failed;
} ta_input;

typedef struct {
    const uint8_t *arguments; /* Borrow the standard WASM signature bytes. */
    uint8_t count;
    uint8_t result;
} ta_type;

typedef struct { uint32_t target, base; } ta_jump;

typedef struct {
    uint32_t argument;
    uint32_t target;
    union { double number; uint64_t bits; ta_jump *jumps; };
    union { uint32_t block_end; uint32_t table_index; uint32_t global_slot; };
    uint8_t opcode;
    bool trims_stack;
    bool carries_value;
} ta_instruction;

/* Register bytecode opcodes and ta_bc_op live in internal.h (shared with Backend A in emit-bc.c). */

/* A prepared instruction's opcode no image has: a call of the plain dispatch (ta_plain_dispatch),
 * set once at preparation, so a guest callee's frame starts without the dispatch's and no other
 * call tests for it. It is disassembled as the call it was. */
enum { TA_OP_DISPATCH_CALL = 199 };

/* Protected ranges and branch destinations are resolved at image preparation. */
typedef struct { uint32_t opening, tag, target, base; } ta_handler;
/* A register-code function's catch: a throw of tag at a register PC in [start, end) goes on at target
 * with its payload in register destination. Innermost first. */
typedef struct { uint32_t start, end, target; uint8_t destination, tag; } ta_bc_handler;
typedef struct {
    const ta_type *type;
    const ta_handler *handlers;
    uint32_t handler_count;
    uint32_t coercion; /* One-based, signature-checked WASM adapter for this import. */
    const uint8_t *source_signature; /* result followed by parameter types */
    ta_bytes name;
    uint32_t name_offset;
    uint8_t callable_kind, source_arity;
    /* The arguments a call can pass it that it reads, plus one: its formals; 0 for every argument (it
     * names arguments, has a rest parameter or is an implicit derived constructor). A spread call
     * wider than the frame drops the rest (d-wide-spread). */
    uint8_t argument_reach;
    /* The adapter's arguments start coercion_depth values below the top: bit 0 of coercion_mask that
     * value, bit 1 the next. */
    uint8_t coercion_depth, coercion_mask;
    const ta_instruction *instructions;
    uint32_t count;
    uint32_t local_count;
    uint32_t root_count; /* Locals plus register-bytecode temporaries to zero, save, and root for GC. */
    uint32_t suspended_width; /* Register code's slots a suspended generator's frame keeps: its locals
                               * and the temporaries live where it suspends (the rest are dead there). */
    uint32_t const_base; /* First constant slot in frame->locals[]. */
    const ta_bc_op *bc;
    const uint8_t *bc_args;
    uint32_t bc_count;
    const ta_bc_handler *bc_handlers;
    uint32_t bc_handler_count;
    const double *constants;
    uint32_t constant_count;
    const double *pool; /* Constants past the register window, which TA_BC_CONST loads. */
    uint32_t pool_count;
    /* The slots a frame of it takes: its locals, then with register code its temporaries and
     * constants; at most TA_MAX_LOCALS. */
    uint32_t frame_width;
    /* Its register code runs as a transactional fast call (ta_run_fast_function): loop-free, few
     * registers, at most cell writes (ta_bc_fast_shape). */
    bool fast_entry;
    bool dispatch_match; /* Signature matches module->plain_dispatch's expected call_indirect type. */
    const uint8_t *local_types; /* local_count of them, in the module's memory. */
} ta_prepared_function;

/* Tables in an image contain only immutable function references. A zero slot is null. */
typedef struct { const uint32_t *slots; uint32_t length; } ta_funcref_table;

typedef struct { uint32_t offset; ta_bytes bytes; } ta_data_segment;

typedef struct {
    ta_binary64 initial;
    uint32_t slot; /* One-based realm slot for mutable globals. */
    uint8_t type;
} ta_global;

/* The image heap: the intrinsics every session of a module reads, built once by
 * ta_tinyscript_prepare in the module's workspace and never changed after (d-image-heap). The slot
 * of handle TA_IMAGE_BASE + k is top - k. A session starts with its well-known ids and root, and
 * copies an image record or array into its own heap before it changes one. */
typedef struct {
    const ta_object *top;
    uint32_t count;
    uint32_t well_known[TA_WELL_KNOWN_COUNT];
    /* The ids the image left 0, which a session may set (its global object, its script
     * environment): a session keeps only these in its record (ta_tinyscript_invocation). */
    uint8_t session_well_known[TA_WELL_KNOWN_COUNT];
    uint32_t session_well_known_count;
    const ta_record *root;
    ta_key_filter read_only_keys; /* Every read-only key the image's records hold. */
    bool has_guest_accessors;
} ta_image_heap;

/* Sets the hot state's override mask from the session's overrides table, as it is swapped in. */
void ta_load_override_mask(ta_tinyscript_executor *state);
/* Builds the image heap at the end of prepare, in the free part of the module's arena. */
bool ta_build_image(ta_tinyscript_module *module, ta_arena *arena);

/* A module namespace's export (d-namespace-object), from tinyscript.namespace: its key's record
 * (offset and units), its binding's and TDZ flag's global indices + 1 (0: a function, no flag), the
 * function's table slot, and the binding's type, which says how its global is boxed. */
typedef struct {
    ta_bytes units;
    uint32_t key, binding, flag, slot;
    uint8_t type;
} ta_namespace_entry;

typedef struct { const ta_namespace_entry *exports; uint32_t count; } ta_namespace_descriptor;

struct ta_tinyscript_module {
    const ta_global *globals;
    uint32_t global_count, mutable_globals;
    const ta_funcref_table *tables;
    uint32_t table_count;
    const ta_type *types;
    const ta_prepared_function *functions; /* Imports, then defined functions: sized from the image at prepare. */
    ta_bytes data;
    const ta_type *const *tags;
    uint32_t tag_count, exception_tag; /* Exported JS tag, one-based. */
    uint32_t start_function; /* One-based, defined () -> (). */
    uint32_t type_count;
    uint32_t function_count;
    uint32_t pages, maximum_pages;
    const ta_data_segment *segments;
    uint32_t segment_count;
    bool memory_writable;
    uint32_t import_count;
    uint16_t imports[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint8_t callable_version; /* tinyscript.functions: 1 without argument reaches, 2 with them. */
    ta_bytes abi_records, callable_records, source_records, layout_records, coercion_records;
    ta_bytes module_texts; /* tinyscript.modules after its version: the count, then each name and text. */
    ta_bytes regexp_records; /* tinyscript.regexp after its version: each program, checked at prepare. */
    const uint32_t *regexp_offsets; /* Each program's offset in regexp_records and its length. */
    uint32_t regexp_count;
    ta_bytes namespace_records; /* tinyscript.namespace after its version, checked at prepare. */
    /* tinyscript.session-variables after its version (d-eval-session-variables): the count, then each
     * variable's name, slot and read-only byte, checked at prepare; empty for an image without it. */
    ta_bytes session_variable_records;
    const ta_namespace_descriptor *namespaces;
    uint32_t namespace_count;
    ta_bytes position_records; /* tinyscript.positions after its version, checked at prepare. */
    ta_bytes bc_records; /* tinyscript.bc after its version: the functions' register code. */
    ta_bytes bc_position_records; /* tinyscript.bc-positions after its version, for register-code stack traces. */
    ta_bytes refused_section; /* The name of a tinyscript.* section this runtime does not know. */
    /* The most the step being decoded may take from the workspace: with less room left, a refusal
     * is LIMIT, not a malformed image. */
    size_t decoding_need;
    /* Each defined function's instructions in the image while undecoded: a function with register
     * code is never decoded. */
    const ta_bytes *bodies;
    const ta_record_shape *const *literal_layouts;
    uint32_t layout_count;
    const uint32_t *literal_index; /* Open-addressed offset+1 table over module->data UTF-16 literals. */
    uint32_t literal_mask;
    int32_t length_offset; /* Offset of literal "length" in module->data, or -1 when absent. */
    uint32_t array_visitor;
    uint8_t unbuilt_families; /* The intrinsic families its image leaves unbuilt (tinyscript.intrinsics). */
    bool families_known; /* It had a tinyscript.intrinsics section. */
    const ta_bytes *source_text; /* Sparse by guest slot, present only in debug images. */
    uint32_t dispatch, definition_driver, own_value_driver, iterable_driver;
    /* The dispatch's indirect call when the dispatch is plain (ta_plain_dispatch): a call of the
     * dispatch then starts a guest callee's frame itself, without the dispatch's. */
    const ta_instruction *plain_dispatch;
    uint32_t dispatch_hook_natives[4];
    uint8_t dispatch_hook_count;
    bool plain_native_dispatch;
    bool explicit_abi;
    bool scalar_abi;
    bool input_memory;
    bool memory_exported;
    bool memory_declared;
    ta_image_heap image;
    /* What a function table slot names: functions, but a linked instance's program's (ta_function_info). */
    const ta_prepared_function *slot_functions;
    bool linked; /* The first member of a ta_linked_instance (d-linked-images). */
};

/* A prepared module's arrays are read-only to the run (a static const module, the built-ins', has
 * them in read-only memory); preparation writes the ones it just allocated through these. */
static inline ta_prepared_function *ta_preparing_functions(ta_tinyscript_module *module)
{
    return (ta_prepared_function *)(uintptr_t)module->functions;
}
static inline ta_type *ta_preparing_types(ta_tinyscript_module *module) { return (ta_type *)(uintptr_t)module->types; }
static inline ta_funcref_table *ta_preparing_tables(ta_tinyscript_module *module)
{
    return (ta_funcref_table *)(uintptr_t)module->tables;
}
static inline ta_global *ta_preparing_globals(ta_tinyscript_module *module) { return (ta_global *)(uintptr_t)module->globals; }
static inline ta_bytes *ta_preparing_bodies(ta_tinyscript_module *module) { return (ta_bytes *)(uintptr_t)module->bodies; }
static inline ta_bytes *ta_preparing_source_text(ta_tinyscript_module *module)
{
    return (ta_bytes *)(uintptr_t)module->source_text;
}
static inline ta_instruction *ta_preparing_instructions(ta_prepared_function *function)
{
    return (ta_instruction *)(uintptr_t)function->instructions;
}

/* Code compiled at run time (linked.c, d-linked-images). An entry is one compiled source, prepared
 * once per executor; an instance is its module beside one program, for that program's sessions;
 * a link is a session's hold on an instance, kept while the session can still reach its code. */
typedef struct ta_linked_entry ta_linked_entry;
typedef struct ta_linked_instance ta_linked_instance;
typedef struct { ta_tinyscript_invocation *session; ta_linked_instance *instance; } ta_linked_link;
typedef struct {
    ta_linked_entry *entries; /* Most recently used first. */
    ta_linked_link *links;
    uint32_t link_count, link_capacity;
    size_t bytes; /* The entries' blocks, at most the executor's compile_cache_bytes. */
    uint32_t next_base; /* Where the next entry's literal references start; never reused. */
    /* Each entry's literal references, ascending (entries' bases only grow): the collector marks
     * those a session's values hold (ta_heap.literals). */
    ta_heap_literal_range *ranges;
    uint32_t range_count, range_capacity;
    ta_linked_entry *library; /* The library image (ta_linked_library), while the cache keeps it. */
    ta_tinyscript_compiler *compiler;
    uint8_t *compiler_space;
    size_t compiler_bytes;
} ta_linked_cache;

/* The bridge frame's function (linked.c), the same for every executor, with or without a compile
 * cache: a frame of it keeps, in local 0, the module (and in guest_realm the realm) its exit makes
 * current again, and in local 1 what its return boxes; it passes a return or a throw through. */
extern const ta_prepared_function ta_bridge_function;
/* A native driver's frame's function (driver.c), likewise shared. */
extern const ta_prepared_function ta_driver_function;
/* The built-ins' bytecode (builtins-bc.c, d-bc-builtins): the module state->module is while a
 * built-in's frame runs, read-only and the same for every executor; and the function of each entry
 * point, by enum ta_builtin_bc_id. */
extern const ta_tinyscript_module ta_builtins_module;
extern const uint32_t ta_builtins_entries[TA_BUILTIN_BC_COUNT];
/* A closure of a built-in's function (builtins.c): its slot in the built-ins' table and how many cells
 * it captures; it records the running guest realm as its own. */
typedef struct { uint32_t slot, count; } ta_builtins_closure_spec;
bool ta_builtins_closure_new(ta_tinyscript_executor *state, const ta_builtins_closure_spec *spec);
/* Whether value is a built-in's closure; then its slot and the guest realm that made it in *found (may be NULL). */
typedef struct { uint32_t slot, realm; } ta_builtins_closure_info;
bool ta_builtins_closure(const ta_tinyscript_executor *state, ta_binary64 value, ta_builtins_closure_info *found);
/* A call of a built-in's exported function (builtins.c), id one of enum ta_builtin_bc_id: its
 * arguments, exactly as many as it declares, start its frame above a bridge, which gives the
 * running module back with its result, a truth result or a return mode's answer as a native's. */
typedef struct {
    uint32_t id;
    const ta_binary64 *args;
    uint32_t count;
    bool truth_result;
    uint8_t return_mode;
} ta_builtin_bc_call;
bool ta_call_builtin_bc(ta_tinyscript_executor *state, const ta_builtin_bc_call *call);

typedef struct {
    const ta_prepared_function *function;
    uint32_t position;
    uint32_t generator; /* The handle of the generator object whose body runs here, or 0. */
    uint32_t value_base;
    bool truth_result; /* Return conversion for bound target @@hasInstance. */
    /* What a return does beyond pushing the result, one byte the common return tests once:
     * TA_RETURN_SAVED, a setter's, returns the assignment value saved below its frame; a Proxy
     * trap's mode (TA_TRAP_HAS to TA_TRAP_CONSTRUCT, ta_trap_result) converts the result, and a
     * set's then returns the saved value too. */
    uint8_t return_mode;
    /* A bridge's: the guest realm its exit makes current again (ta_guest_realm_switch). */
    uint16_t guest_realm;
    /* Its function's frame_width slots, in a segment of the executor's locals that ends at
     * segment_end: where the executor's next locals start again once the frame is left. */
    ta_binary64 *locals, *segment_end;
} ta_frame;

/* A block of payloads beside the main block: an overflow block, whose header this is, or a main
 * block retired when handles outgrew it, whose header lies at its free end. */
typedef struct ta_overflow { struct ta_overflow *next; size_t bytes; uint8_t *start; } ta_overflow;

/* What a heap from the allocator took beyond its main block since the last safe point, which
 * compacts it away (ta_heap_safe_point): the running session's, so the executor's. */
typedef struct {
    ta_overflow *blocks;  /* Newest first. */
    ta_arena room;        /* The newest overflow block's free part. */
    size_t floor;         /* Once closed, where the main block's payloads end: the gap above is the handles'. */
    bool closed;          /* Payloads go to overflow blocks until the next collection. */
} ta_heap_overflow;

/* A restartable native's conversion journal while its C call runs (d-native-coercion-replay): the
 * replay driver's window array (journal, a handle) holds, from first on, the (object, primitive)
 * pairs earlier conversions logged, logged of them; a conversion consumes them in order from cursor
 * and, past the last, asks for the next (requested, with the object and how to convert it). It
 * lives on the C stack of ta_call_native. Its snapshots are values the native read before a
 * conversion (ta_replay_snapshot): stored of them came from the window, which keeps them between
 * the frame and the pairs; an attempt reads them in order and appends those it reads live. Once
 * closed (ta_replay_close), a conversion past the logged ones is refused instead of requested: the
 * native's later conversions interleave with reads a retry would repeat after them. */
enum { TA_REPLAY_SNAPSHOTS = 4 };
/* A getter that is guest code is journaled as a conversion is: its pair is (the getter, its value),
 * and a request for it names the getter (object) and its receiver, with getter set. A Proxy's get
 * trap is too, with trap also set: its pair is (the proxy, the trap's value), and its request names
 * the proxy (object) and the key (receiver). */
typedef struct {
    uint32_t journal, first, logged, cursor;
    ta_binary64 object, receiver;
    uint8_t hint;
    bool exotic, requested, getter, trap, closed;
    uint8_t snapshot_count, snapshot_stored, snapshot_cursor;
    double snapshots[TA_REPLAY_SNAPSHOTS];
    ta_typed_fill fill;
    /* A slice whose species is not the intrinsic constructor: its range, converted, for the visit
     * driver (ta_replay_slice), when slice_requested. */
    ta_typed_range slice;
    bool slice_requested;
} ta_replay;

/* The executor: the state the run loop and the built-ins work on. One per host thread; the sessions
 * that share it take turns. Its first part is the running session's state, made from the session's
 * record on entry (ta_enter): the part the inline helpers reach first (builtin.h), up to hot.fields,
 * then the fields from module up to layout_fields. A session at rest keeps only ta_session_kept of
 * it; one parked mid-run keeps the whole part, with its live values and frames, in its own heap. The
 * rest (the field, key and layout caches, the value stack and the frames) is the executor's, lent
 * to whichever session runs. */
struct ta_tinyscript_executor {
    ta_hot_state hot;
    /* The code running now: program, a linked instance beside it, or the built-ins' module. */
    const ta_tinyscript_module *module;
    /* The session's prepared program, whatever code runs: its image heap, globals, memory, literals,
     * tables, regular expressions and namespaces are the session's (d-bc-builtins). */
    const ta_tinyscript_module *program;
    ta_binary64 *globals;
    ta_binary64 *slots;
    uint32_t slot_count;
    uint64_t result_bits;
    ta_tinyscript_outcome effect;
    uint8_t result_type;
    uint32_t frame_count;
    uint64_t next_request;
    ta_bytes input;
    ta_wire_join cli_arguments;
    ta_buffer host_packet, host_scratch;
    uint8_t *workspace_start, *workspace_end; /* The session's workspace. */
    uint32_t pages;
    size_t collect_below;
    uint32_t kept_head;
    bool host_globals;
    bool started;
    uint8_t protocol; /* The host protocol version the session speaks: 1 or 2. */
    uint32_t initializing; /* Frame depth of the active or failed module start. */
    ta_ordered_table *symbols;
    uint32_t nonextensible_natives; /* A set handle: the native ids made non-extensible, once one was. */
    uint32_t pending_intrinsic;
    /* The import a linked image's linked_call_frame call came through, which says what it stands in
     * for (ta_linked_call_out): set by the intrinsic step just before that call. */
    uint32_t linked_import;
    /* A call's arguments past its frame's width (d-call-overflow): an array handle, from where a
     * call makes it to the frame that takes it, with no guest code between. A spread call's list sets
     * it for the dispatch or a direct call's callee; the dispatch sets it for a guest callee that
     * reads its arguments or a rest parameter, whose prologue takes it. Zero when none is under way. */
    uint32_t call_overflow;
    bool effect_truth_result;
    /* The guest realm whose intrinsics hot.well_known and hot.root hold: 0, the program's, unless a
     * bridge entered another (p4-realms). A session at rest is in its program's. */
    uint16_t guest_realm;
    /* An effect native's result, which the reply or the run past its notification leaves: undefined for a
     * void effect, setTimeout's id; 0 for none. Never a heap value, so the collector does not trace it. */
    uint64_t effect_result;
    uint8_t effect_date_result; /* A clock effect of Date's: the reply makes its ta_date_form, or 0. */
    bool effect_intl_result; /* Intl's intl.localeData request: the reply is cached and the call made again (intl-host.c). */
    /* An Atomics request (TA_ATOMICS_WAIT, _WAITASYNC, _NOTIFY; 0 for none): its reply is checked, and
     * waitAsync's makes the call's result (atomics-host.c). */
    uint8_t effect_atomics;
    uint32_t resume_kind;
    uint32_t iterator_result_layout; /* Weak; invalidated when collecting. */
    uint32_t overrides; /* A map handle: image handle -> the session's copy, once one was copied. */
    uint32_t promise_jobs; /* An array handle: the queued promise jobs from promise_head on; zero when none is queued. */
    uint32_t promise_head;
    /* A map handle: each in-flight async host request's id -> its promise's [resolve, reject]
     * (host protocol version 2); zero when none is in flight. A session holding one parks whole. */
    uint32_t pending_requests;
    /* A Uint8Array handle holding the host buffers ta_tinyscript_set_host_buffers gave, so a session
     * at rest keeps them; zero when none were given. */
    uint32_t host_buffers;
    bool promise_draining; /* The promise driver runs below the export's kept outcome. */
    uint32_t layout_head; /* Head of the session's live TA_OBJECT_LAYOUT list (list_next). */
    bool packed; /* Packed at its last park, not settled since: its overflow waits for the next park. */
    uint32_t fuel_credit; /* Partial fuel banked for an unsplit register instruction across runs. */
    /* A host that runs the module's guest functions itself (the wasm-host runtime calling the user
     * module's table), NULL in a native run. A native (a driver's callback, call, apply) that calls
     * the module's function at index (into module->functions) asks it first, the generic entry's
     * window laid out from the call's base: the receiver, the arguments, the callee, new.target and
     * the count. False: the interpreter starts the function's frame. True: it ran, its result left
     * on the value stack's top, or it failed as an intrinsic does (pending_error, or a status other
     * than YIELD). A construct or a Proxy trap's call never asks. */
    bool (*external_call)(ta_tinyscript_executor *state, uint32_t function);
    /* A host's drain takes no further promise job once the heap's used bytes reach this, and ends
     * with the jobs queued, so that the host collects before the next (0: no limit). Set after a
     * realm opens; the wasm-host runtime's, which collects between its calls and at an intrinsic's
     * entry, not inside a run of its own. */
    size_t drain_heap_limit;
    /* Words a host's collection roots beside the executor's own (the wasm-host runtime's shadow stack
     * of the module's frames, docs/wasm-host.md), set only while it collects. */
    const uint64_t *host_roots;
    size_t host_root_count;
    ta_heap_overflow overflow;
    /* Shape descriptors are immutable. Reuse an own slot across instances;
     * writes change its value and compaction invalidates recycled layout IDs. */
    struct { uint32_t layout, slot, epoch; int32_t name; } layout_fields[TA_LAYOUT_CACHE_SIZE];
    uint32_t layout_epoch;
    /* The session's copy of an image handle, 0 for none (ta_override_of), valid in its layout_epoch:
     * a copy, once made, stays the handle's for the session. */
    struct { uint32_t image, copy, epoch; } image_overrides[TA_OVERRIDE_CACHE_SIZE];
    /* A native's property read: an own one (epoch 0) holds until the built-ins are patched; an
     * inherited one, from Function.prototype or Object.prototype, while no prototype is written
     * (the hot state's field_epoch). */
    struct { uint32_t native, epoch; int32_t name; uint64_t value; } native_fields[64];
    /* The current session's layouts by parent and last key: weak links, rebuilt from its live
     * layouts after a collection, and at its first new layout after it is swapped in. */
    uint32_t layout_buckets[TA_LAYOUT_BUCKETS];
    bool layouts_indexed;
    bool packing; /* The collection packs the main block to its live bytes (ta_pack_parked). */
    bool pressure; /* The collection is a running heap's whose gap is spent (ta_collect_under_pressure). */
    ta_tinyscript_invocation *current; /* The session swapped in, or NULL. */
    ta_replay *replay; /* A restartable native's journal during its C call, else NULL; never kept. */
    /* Where the last thrown value was first thrown, for ta_tinyscript_read_exception: the session
     * that threw it, the value's bits, and the top frame's function and instruction then. A rethrow
     * of the same value (a catch's, a finally's) keeps the first site. Not the session's: it is read
     * right after the throw, before another session runs. */
    struct {
        const ta_tinyscript_invocation *owner;
        uint64_t bits;
        const ta_prepared_function *function;
        uint32_t instruction;
        /* An error's creation site has the frames below too: an image's drivers (a construction's, a
         * native's) have no source position, and the first frame below them that has one is where the
         * error was made (ta_error_site). */
        struct { const ta_prepared_function *function; uint32_t instruction; } below[TA_ERROR_SITE_FRAMES];
    } thrown;
    ta_tinyscript_allocator allocator; /* The heaps of realms opened without a workspace. */
    ta_tinyscript_shared_memory shared; /* SharedArrayBuffer's blocks (d-shared-memory); create NULL: none. */
    /* Code compiled at run time: its cache, from the allocator at the first compile (NULL before),
     * and the executor request's compile_cache_bytes (zero without an allocator). */
    ta_linked_cache *linked;
    size_t compile_cache_bytes;
    uint32_t realms; /* Realms open on the executor: it closes only when none is. */
    /* The frames past frames[]: chunks of TA_FRAME_CHUNK from the allocator, made as a call first goes
     * that deep and kept until the executor closes; frame_limit frames in all (a RangeError past it). */
    ta_frame **frame_chunks;
    uint32_t frame_chunk_count, frame_chunk_capacity, frame_limit;
    /* The executor's own workspace past it (ta_tinyscript_open_executor), which frames and locals
     * past the inline ones take first, before the allocator; NULL for an executor in a realm's. */
    uint8_t *rest_base, *rest_top, *rest_end;
    /* Where the next frame's locals go, and the end of their segment: local_inline, or a segment of
     * local_chunks, from the allocator as calls first need it and kept until the executor closes. */
    ta_binary64 *local_top, *local_end;
    ta_binary64 **local_chunks;
    uint32_t local_chunk_count, local_chunk_capacity;
    /* A regular expression's backtrack stack once a match outgrew the workspace's: from the allocator,
     * doubled as matches need it and kept until the executor closes (ta_regexp_grow). */
    uint32_t *regexp_stack;
    uint32_t regexp_stack_words;
    /* The workspace after this header is initialized by live range or cache sentinel. */
    ta_frame frames[TA_FRAME_INLINE];
    ta_binary64 local_inline[TA_LOCAL_INLINE];
    /* A regular expression match's captures, registers and backtrack stack (ta_regexp_workspace),
     * and in its last words the journal of a native that may pause (ta_native_journal_of). */
    union {
        uint32_t regexp_words[TA_REGEXP_WORDS];
        struct {
            uint32_t engine[TA_REGEXP_WORDS - TA_NATIVE_JOURNAL_WORDS];
            ta_native_journal journal;
        } native;
    };
};

/* The frame at depth index past the inline ones, in its chunk. */
ta_frame *ta_chunk_frame(ta_tinyscript_executor *state, uint32_t index) __attribute__((cold));

/* The frame at depth index (0 the outermost): inline, or in its chunk. */
static inline ta_frame *ta_frame_at(ta_tinyscript_executor *state, uint32_t index)
{
    if (__builtin_expect(index < TA_FRAME_INLINE, 1)) return &state->frames[index];
    return ta_chunk_frame(state, index);
}

/* The running frame. */
static inline ta_frame *ta_frame_top(ta_tinyscript_executor *state)
{
    return ta_frame_at(state, state->frame_count - 1);
}

/* A frame past the inline ones, in a chunk made from the allocator; NULL with a RangeError raised
 * past the executor's frame limit, with the value stack nearly full, or with no allocator. */
ta_frame *ta_grow_frames(ta_tinyscript_executor *state) __attribute__((cold));

/* A segment of locals with room for width slots past the current one's: the next one, made from the
 * allocator the first time; NULL with a RangeError raised without an allocator or room. */
ta_binary64 *ta_grow_locals(ta_tinyscript_executor *state, uint32_t width) __attribute__((cold));

/* A new frame on top, frame_count counting it, with width slots of locals; NULL with a RangeError
 * raised past the frame limit or the locals the executor can have. */
static inline ta_frame *ta_push_frame(ta_tinyscript_executor *state, uint32_t width)
{
    uint32_t index = state->frame_count;
    ta_binary64 *locals = state->local_top;
    if (__builtin_expect(index >= TA_FRAME_INLINE || (size_t)(state->local_end - locals) < width, 0)) {
        if ((size_t)(state->local_end - locals) < width && (locals = ta_grow_locals(state, width)) == NULL) return NULL;
        ta_frame *frame = index >= TA_FRAME_INLINE ? ta_grow_frames(state) : &state->frames[state->frame_count++];
        if (frame == NULL) return NULL;
        frame->locals = locals;
        frame->segment_end = state->local_end;
        state->local_top = locals + width;
        return frame;
    }
    state->frame_count = index + 1;
    ta_frame *frame = &state->frames[index];
    frame->locals = locals;
    frame->segment_end = state->local_end;
    state->local_top = locals + width;
    return frame;
}

/* Leaves the top frame: its locals are the next frame's to take. */
static inline const ta_frame *ta_pop_frame(ta_tinyscript_executor *state)
{
    const ta_frame *frame = ta_frame_at(state, --state->frame_count);
    state->local_top = frame->locals;
    state->local_end = frame->segment_end;
    return frame;
}

/* Leaves every frame from depth up (frame_count becomes depth). */
static inline void ta_cut_frames(ta_tinyscript_executor *state, uint32_t depth)
{
    if (depth >= state->frame_count) return;
    const ta_frame *frame = ta_frame_at(state, depth);
    state->local_top = frame->locals;
    state->local_end = frame->segment_end;
    state->frame_count = depth;
}

/* No frames: the locals start at the inline segment again. */
static inline void ta_clear_frames(ta_tinyscript_executor *state)
{
    state->frame_count = 0;
    state->local_top = state->local_inline;
    state->local_end = state->local_inline + TA_LOCAL_INLINE;
}
/* The chunks back to the allocator (ta_tinyscript_close_executor). */
void ta_release_frames(ta_tinyscript_executor *state);

enum {
    TA_SESSION_HOT_BYTES = offsetof(ta_hot_state, fields),
    TA_SESSION_REST_START = offsetof(ta_tinyscript_executor, module),
    TA_SESSION_REST_BYTES = offsetof(ta_tinyscript_executor, layout_fields) - TA_SESSION_REST_START,
};


/* A heap from the host's allocator: its main block, and the overflow blocks allocations that did not
 * fit its gap took between safe points (the executor's overflow). The next safe point
 * (ta_heap_safe_point) compacts them all into one main block. Empty (no main) for a heap in a
 * caller's workspace. */
struct ta_arena_spill { /* Its blocks are its session's executor's allocator's. */
    uint8_t *main;        /* The main block: payloads, gap, handles, then linear memory. */
    /* A packed heap (ta_pack_parked) keeps its payloads pinned: the first pinned_used bytes of the
     * main block when pinned_main, else of tail's. At rest the heap is its main block and at most
     * tail beside it, an exact block of payloads, which a run's overflow blocks follow. */
    ta_overflow *tail;
    /* Bytes of the main block; in all blocks, the record's included; and their most, at most
     * TA_HEAP_CEILING (the ceiling bounds the others). */
    uint32_t main_bytes, total, ceiling;
    uint32_t pinned_used;
    bool pinned_main;
    bool oversized;       /* The last collection kept a main block whose gap was above its keep band. */
    bool pressed;         /* The last collection was a running heap's whose gap was spent (d-heap-gap). */
};

/* What a session at rest keeps of the executor's state between events: no frames or values, no
 * error pending, no host buffers or input of the call's (ta_park). The rest of the executor's
 * session part is derived from the record and its heap, or starts empty, when it runs again. */
typedef struct {
    const ta_tinyscript_module *module;
    const ta_record *root;
    ta_ordered_table *symbols;
    uint64_t result_bits, next_request;
    double result_number;
    uint32_t used, capacity, collect_below; /* Of its heap's main block, at most TA_HEAP_CEILING. */
    uint32_t object_count, free_head, slot_count, pages, kept_head, initializing;
    /* No intrinsic pends at rest (its readers need EFFECT or SUSPENDED): host_buffers takes its place. */
    uint32_t nonextensible_natives, host_buffers, iterator_result_layout, overrides, layout_head, read_only_mask;
    uint8_t status, result_type, flags;
    bool parked_block : 1; /* The full state lies in a block of the allocator's (parked_at). */
    bool protocol_v2 : 1; /* The session speaks host protocol version 2. */
    bool builtins_patched : 1; /* A global or built-in namespace record was written. */
    bool has_proxies : 1; /* At least one Proxy has been constructed in this session. */
    bool has_prototype_proxies : 1; /* A Proxy has been some object's prototype. */
    bool has_shared : 1; /* The session has held a shared memory block (d-shared-memory). */
    bool has_read_only_index : 1; /* At least one numeric index (or boxed string) became read-only. */
} ta_session_kept;

/* A session: what of the executor's state it owns, kept here while another session runs. A session
 * at rest keeps only kept; any other writes the executor's whole session part, its live values and
 * frames to parked_at: above its heap's bump pointer, or a block of its own when they do not fit
 * there, until it runs again; nothing allocates there meanwhile, since every call swaps the session
 * in first. A session never moves: its heap's blocks do. */
struct ta_tinyscript_invocation {
    ta_tinyscript_executor *executor;
    uint8_t *parked_at;
    const ta_tinyscript_time_zone *time_zone; /* The realm request's, borrowed; NULL: UTC. */
    uint32_t parked; /* Bytes at parked_at; 0 for a session at rest. */
    uint32_t record_bytes;  /* This record with its slots and globals, when the allocator's. */
    union {
        ta_arena_spill spill; /* A heap from the allocator. */
        struct { uint8_t *heap, *start, *end; } workspace; /* A heap in the caller's workspace, at rest. */
    };
    ta_session_kept kept;
    uint32_t well_known[]; /* The module's session_well_known entries, in their order. */
};

/* A heap from the allocator opens at TA_HEAP_INITIAL; overflow blocks take what create() needs
 * beyond it, and the first collection sizes it from its live bytes (d-heap-sizing). */
enum { TA_HEAP_INITIAL = 1024, TA_HEAP_MINIMUM_FREE = 512, TA_HEAP_ROUND = 256 };
/* The most a session's heap takes, its record included: a larger workspace or ceiling is used up to
 * it, so the session record counts its heap in 32 bits. */
static const size_t TA_HEAP_CEILING = UINT32_MAX - 4095;

/* A parked session's heap is packed to its live bytes when its gap is above max(held / 4, this); a
 * packed session's overflow blocks wait for its next park while they hold at most
 * TA_HEAP_PACKED_OVERFLOW bytes, and that park moves only the payloads outside its pinned ones,
 * until the pinned block's dead bytes pass max(held / 8, TA_HEAP_PINNED_DEAD_MINIMUM)
 * (ta_pack_parked, d-pinned-main). */
enum {
    TA_HEAP_PACK_MINIMUM = 256,
    TA_HEAP_PACKED_OVERFLOW = 16384,
    TA_HEAP_PINNED_DEAD_MINIMUM = 64,
    TA_HEAP_PACK_HEADROOM_MIN = 2048,
    TA_HEAP_PACK_ACTIVE_GAP = 65536
};

/* At a safe point (no built-in holds a pointer into the heap): settle a heap from the allocator whose
 * gap fell below its threshold or that took overflow blocks. */
bool ta_heap_settle(ta_tinyscript_executor *state);
static inline __attribute__((always_inline)) void ta_heap_safe_point(ta_tinyscript_executor *state)
{
    if (__builtin_expect(state->hot.managed.spill != NULL, 0) &&
        state->hot.managed.capacity - state->hot.managed.used < state->collect_below)
        ta_heap_settle(state);
}

/* The executor running `session`, which it swaps in first; NULL when the executor's current
 * session could not park its live frames (LIMIT). ta_swap_in returns at once for the current
 * session; ta_enter makes that compare inline, the entry points' fast path. */
ta_tinyscript_executor *ta_swap_in(ta_tinyscript_invocation *session);
static inline ta_tinyscript_executor *ta_enter(ta_tinyscript_invocation *session)
{
    ta_tinyscript_executor *executor = session->executor;
    return executor->current == session ? executor : ta_swap_in(session);
}

/* wasm.c */
/* A throw site (tinyscript.positions): given its function's WASM index and its instruction, the file,
 * line and column of the entry covering it, a line of 0 when none does. False when the records are
 * malformed. */
typedef struct { uint32_t function, instruction; ta_bytes file; uint32_t line, column; } ta_throw_position;
bool ta_find_position(ta_bytes records, ta_throw_position *position);
uint8_t ta_byte(ta_input *input);
uint32_t ta_unsigned(ta_input *input);
ta_bytes ta_slice(ta_input *input, size_t count);
ta_bytes ta_read_name(ta_input *input);

/* wasm.c: a prepare; a linked one builds no image heap, and reports the workspace it used. */
typedef struct {
    const ta_tinyscript_prepare_request *request;
    ta_tinyscript_prepare_result *result;
    bool linked;
    bool builtins; /* The built-ins' image (tools/compile-builtins.c): it may import privileged intrinsics. */
    size_t used;
} ta_prepare_call;
ta_tinyscript_status ta_prepare_module(ta_prepare_call *call);

/* linked.c (d-linked-images) */
/* A call of a function object no program slot names, from ta_call_native: its window lies at
 * frame, under its count's arguments, its receiver (or new.target) below it at base. */
typedef struct { uint32_t base, frame, count; bool construct, truth_result; } ta_linked_site;
bool ta_linked_call(ta_tinyscript_executor *state, const ta_linked_site *site);
/* A member of the wider visitor called where the running module has none (a computed key, a value):
 * the call runs in the library image's wider visitor, compiled at the executor's first such call. */
typedef struct { ta_binary64 list, callback, option; uint32_t mode, base; bool truth_result, resumed, has_option; } ta_library_call;
bool ta_linked_library(ta_tinyscript_executor *state, const ta_library_call *call);
/* A generator compiled at run time: the module of its closure's image, NULL for no linked closure;
 * and the bridge frame a resume pushes when that module is not the running one (it gives the running
 * module back when the generator leaves, with its truth result). */
const ta_tinyscript_module *ta_linked_closure_module(const ta_tinyscript_executor *state, ta_binary64 closure, uint32_t *realm);
bool ta_linked_bridge(ta_tinyscript_executor *state, uint32_t base, bool truth_result);
/* A linked image's or the built-ins' module, as prepared: its closure_new imports make the closures
 * of its own (linked_function), and its calls of a callee it does not know take a bridge back to the
 * program (linked_call_frame). */
void ta_link_imports(ta_tinyscript_module *module);
/* new Function(...) and its kin: the call's arguments, where its result goes, the kind
 * (ta_dynamic_kind of the native), whether a truth result is wanted, and a construct's new target
 * when it is not the constructor itself (bits 0 for none), which gives the function its prototype. */
typedef struct { ta_native_arguments args; uint32_t base, kind; bool truth_result; ta_binary64 new_target; } ta_dynamic_call;
bool ta_dynamic_function(ta_tinyscript_executor *state, const ta_dynamic_call *call);
uint32_t ta_dynamic_kind(uint32_t native);
bool ta_indirect_eval(ta_tinyscript_executor *state, const ta_dynamic_call *call);
bool ta_evaluate_script(ta_tinyscript_executor *state, const ta_dynamic_call *call);
/* tinyscript:compiler's createRealm, and the evalScript of the record it returns, whose kind is the
 * guest realm it compiles in. */
bool ta_create_realm(ta_tinyscript_executor *state, const ta_dynamic_call *call);
bool ta_realm_eval_script(ta_tinyscript_executor *state, const ta_dynamic_call *call);
/* A new guest realm (ta_guest_realm_create) for createRealm and new ShadowRealm: UNSUPPORTED without
 * an executor allocator and a compile cache, since its code runs through bridges that carry it. */
bool ta_guest_realm_open(ta_tinyscript_executor *state, uint32_t *realm);
/* source, a string, compiled as a Script in the guest realm and its run started (its var and function
 * declarations the realm's globals): its main's frame pushed above a bridge that gives the caller's
 * realm back, the Script's completion value its result. A
 * source that does not compile is the running realm's SyntaxError, raised before anything runs. With
 * module, source is a module's text, compiled as an instance of the realm's own whose result is a
 * record of its exports' values (ShadowRealm's importValue). */
typedef struct { ta_binary64 source; uint32_t realm; bool module; } ta_guest_eval;
bool ta_guest_realm_eval(ta_tinyscript_executor *state, const ta_guest_eval *eval);

/* realm.c: guest realms (p4-realms), JavaScript realms beside the program's in one session heap.
 * A session that never creates one has no table and never reaches these. Each realm's record keeps
 * its well-known ids and its root while another is current; switching saves the current realm's
 * into its record, loads the target's and clears the caches that hold its answers. */
bool ta_guest_realm_switch(ta_tinyscript_executor *state, uint32_t target);
/* The program's realm again where frames are dropped without their bridges (a run's end, a trap). */
static inline void ta_guest_realm_home(ta_tinyscript_executor *state)
{
    if (__builtin_expect(state->guest_realm != 0, 0)) ta_guest_realm_switch(state, 0);
}
/* A new guest realm, its intrinsics built in the session's heap; *realm its index. */
bool ta_guest_realm_create(ta_tinyscript_executor *state, uint32_t *realm);
/* A guest realm's well-known id (TA_WELL_KNOWN_*), 0 for a realm the table lacks. */
typedef struct { uint32_t realm, id; } ta_guest_realm_query;
uint32_t ta_guest_realm_well_known(ta_tinyscript_executor *state, ta_guest_realm_query query);
/* A direct eval's call (lower-tree-expression.c, ta_tree_direct_eval_call): source, environment and
 * records, the caller's this as receiver, where its result goes, whether a truth result is wanted. */
typedef struct { ta_native_arguments args; ta_binary64 receiver; uint32_t base; bool truth_result; } ta_direct_call;
bool ta_direct_eval(ta_tinyscript_executor *state, const ta_direct_call *call);
/* compile_source, linked_function and linked_call_frame, from the run loop. */
bool ta_linked_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* The compile that paused for fuel (TA_ERROR_PAUSED with no resume object), its operands still on
 * the stack: compile_source's or a library call's (ta_linked_library); it compiles now, whatever the
 * run's fuel. */
bool ta_linked_resume(ta_tinyscript_executor *state);
/* An unreachable instruction: the bridge's markers, else a trap. */
bool ta_unreachable(ta_tinyscript_executor *state, const ta_instruction *op);
/* Where a function of code compiled at run time threw (ta_tinyscript_read_exception): position's
 * instruction is set; false when no live entry holds the function or its image has no position. */
bool ta_linked_position(const ta_tinyscript_executor *state, const ta_prepared_function *function, ta_throw_position *position);
/* function_slot and dispatch_slot of a value no program slot names. */
bool ta_linked_slot(ta_tinyscript_executor *state, uint32_t intrinsic, ta_binary64 value);
/* Around a collection: the cache's literal ranges given to the trace, then the session's links
 * to code it can no longer reach dropped. */
void ta_linked_collecting(const ta_tinyscript_executor *state, ta_heap *heap);
void ta_linked_collected(ta_tinyscript_executor *state);
void ta_linked_forget(ta_tinyscript_executor *executor, const ta_tinyscript_invocation *session);
/* Gives every entry, instance and link of the executor's cache back to its allocator. */
void ta_linked_close(ta_tinyscript_executor *executor);

/* interpreter.c */
/* Undo log for closure cell writes inside a register block or fast inline call, rolled back on
 * guard failure so re-execution from the expression's resume PC never doubles a mutation. */
enum { TA_CELL_UNDO_LIMIT = 4 };
typedef struct { ta_object *cell; uint64_t previous; uint8_t operation; } ta_cell_undo;
typedef struct { ta_cell_undo entries[TA_CELL_UNDO_LIMIT]; uint32_t count; } ta_cell_undo_log;

/* Fast inline execution of a function whose body is a loop-free block DAG (d-speed-plan). */
typedef struct {
    ta_binary64 receiver, callee;
    const ta_binary64 *arguments;
    uint32_t count;
    uint32_t budget;
    ta_cell_undo_log *undo;
    uint8_t undo_operation;
    ta_binary64 result;
    uint32_t cost;
} ta_fast_call;
bool ta_run_fast_function(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call);
bool ta_start_frame(ta_tinyscript_executor *invocation, const ta_prepared_function *function);
/* Throws value from the top frame's current call, as a guest throw there would: a host's thrown
 * reply (d-thrown-reply). False when no handler takes it (the status is then THROWN). */
bool ta_throw_value(ta_tinyscript_executor *state, ta_binary64 value);
bool ta_enter_export(ta_tinyscript_executor *state, const ta_prepared_function *fn);
const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name);
bool ta_grow_memory(ta_tinyscript_executor *state, uint32_t delta);
void ta_linear_copy(ta_tinyscript_executor *state, uint64_t address, ta_bytes data);
bool ta_effect(ta_tinyscript_executor *invocation, uint32_t intrinsic);
/* Runs the imported intrinsic callee on the value stack as a call of it does: its operands on top,
 * its result pushed, or a frame started; false with the status set when it stops the run. */
bool ta_step_intrinsic(ta_tinyscript_executor *invocation, uint32_t callee);
uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right);

/* prepare.c */
bool ta_bind_source_text(ta_tinyscript_module *module, ta_arena *arena);
bool ta_finish_abi(ta_tinyscript_module *module);
bool ta_prepare_layouts(ta_tinyscript_module *module, ta_arena *arena);
/* After the register code is loaded: the image's literals by their text, for JSON.parse's keys. */
void ta_prepare_literal_index(ta_tinyscript_module *module, ta_arena *arena);

/* realm.c */
ta_tinyscript_status ta_executor_run(ta_tinyscript_executor *invocation, uint64_t fuel, ta_tinyscript_outcome *outcome);
/* A value to write as CBOR, and the scratch its frames take. */
/* shared: a SharedArrayBuffer may be written, as host protocol v2's shared tag (a request's
 * arguments); the slot and result readers leave it false, so they refuse one (d-shared-memory). */
typedef struct { ta_binary64 value; ta_buffer scratch; bool shared; } ta_cbor_export;
ta_tinyscript_status ta_export_cbor(ta_tinyscript_executor *realm, ta_cbor_export source, ta_buffer *output);
bool ta_collect_paused(ta_tinyscript_executor *state, ta_buffer scratch, ta_tinyscript_collection *result);
/* interpreter.c: a collection at a boundary where every operand lives in a frame or the value stack,
 * once the heap's gap is below collect_below: an intrinsic's step, a driver's step. */
void ta_collect_under_pressure(ta_tinyscript_executor *state);

/* object.c */
bool ta_text_index(ta_bytes units, const ta_key *key);
void ta_string_key_units(ta_key *key, ta_bytes units);
bool ta_is_native_name(const ta_key *key, unsigned id);
bool ta_construct_literal(ta_tinyscript_executor *state, unsigned count);

/* property.c */
bool ta_enter_accessor(ta_tinyscript_executor *state, const ta_accessor_call *call);
/* proxy.c (d-proxy-slice) */
/* A property read, write or `in` whose receiver is a Proxy: the operands were popped (name and
 * value as given); the result or a placeholder is pushed and a trap planned into call, which is
 * NULL when a built-in reaches the proxy (refused). reflect: a write is Reflect.set's, whose answer is
 * a boolean (a forwarded data write answers false where it fails; a setter's saved result is true; a
 * set trap's frame takes TA_RETURN_REFLECT_SET once entered). */
typedef struct { uint32_t intrinsic; ta_binary64 proxy, name, value, receiver; bool reflect; } ta_proxy_request;
bool ta_proxy_access(ta_tinyscript_executor *state, const ta_proxy_request *request, ta_accessor_call *call);
/* delete of a Proxy's property in guest code: the deleteProperty trap, or the target's. */
bool ta_proxy_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name);
/* Reflect.deleteProperty(proxy, name): the same, answering a boolean (TA_RETURN_REFLECT_DELETE). */
bool ta_proxy_reflect_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name);
/* Object's and Reflect's isExtensible, preventExtensions, setPrototypeOf and defineProperty with a
 * proxy as their object: its trap on a guest frame (started), whose return mode answers; with no
 * trap down the chain, *object is the last target, whose method the caller runs. */
bool ta_proxy_object_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation, ta_proxy_answer answer);
/* The proxy's target, handler and get trap (parts[0] to [2]), for the trap call a restartable
 * native journals (d-native-coercion-replay); a TypeError once revoked. */
bool ta_proxy_get_trap(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 parts[3]);
/* Whether the key is a proxy's own property (mode TA_RETURN_OWNED or _VALUE) or its own enumerable one
 * (TA_RETURN_ENUMERABLE or _VALUE), by Object.getOwnPropertyDescriptor through its trap: answered on
 * the stack, or by the frame it starts. */
typedef struct { ta_binary64 proxy, name; uint8_t mode; } ta_own_route;
bool ta_proxy_own_test(ta_tinyscript_executor *state, const ta_own_route *route);
/* The frame of a planned trap (ta_complete_access), whose arguments are on the value stack. */
/* proxySlots(value) in the Proxy internal methods' bodies: [target, handler] of a proxy, undefined for
 * any other value, a TypeError once the proxy is revoked. */
bool ta_proxy_slots(ta_tinyscript_executor *state, ta_binary64 value);
/* Proxy.revocable(target, handler), and its revoker's call on the proxy it binds. */
bool ta_proxy_revocable(ta_tinyscript_executor *state, ta_native_arguments args);
bool ta_proxy_revoke(ta_tinyscript_executor *state, ta_binary64 proxy);
/* Object.keys, values, entries, getOwnPropertyNames, getOwnPropertySymbols or Reflect.ownKeys (op, the listing intrinsic) given a proxy: the native's generic call,
 * which runs their guest body (d-native-reentry). */
bool ta_proxy_listing(ta_tinyscript_executor *state, uint32_t op);
bool ta_enter_trap(ta_tinyscript_executor *state, const ta_accessor_call *call);
/* The return of a trap's frame (ta_leave_frame): its result converted by its mode and pushed, or a
 * set's saved value; false when the conversion threw. */
bool ta_trap_return(ta_tinyscript_executor *state, uint8_t mode, ta_binary64 value);
bool ta_call_unary(ta_tinyscript_executor *state);
bool ta_read_getter(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *bits);
bool ta_read_field(ta_tinyscript_executor *state, ta_field_read *read);
unsigned ta_member_function(const ta_tinyscript_executor *state, uint8_t kind, const ta_key *key);
bool ta_inherited_method(const ta_tinyscript_executor *state, ta_property_reference field, ta_binary64 *value);
bool ta_builtin_override(ta_tinyscript_executor *state);
bool ta_vm_property_on(ta_tinyscript_executor *state, uint32_t intrinsic, const ta_binary64 *actual);

/* namespace.c (d-namespace-object) */
bool ta_module_namespace_new(ta_tinyscript_executor *state);
const ta_namespace_entry *ta_module_namespace_find(const ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key);
bool ta_module_namespace_read(const ta_tinyscript_executor *state, const ta_namespace_entry *entry, ta_binary64 *value);
/* Whether the namespace exports toString or valueOf, which OrdinaryToPrimitive would call: a conversion
 * of it is refused, not the TypeError a namespace without them throws. */
bool ta_module_namespace_converts(const ta_tinyscript_executor *state, ta_binary64 receiver);
bool ta_module_namespace_access(ta_tinyscript_executor *state, uint32_t intrinsic, const ta_binary64 *operands);
bool ta_module_namespace_initialized(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key);

/* own-property.c */
bool ta_needs_own_visits(const ta_tinyscript_executor *state, ta_binary64 source);
bool ta_object_spread(ta_tinyscript_executor *state);
bool ta_concat_item(ta_tinyscript_executor *state);
/* A visit of source's own properties for op (an intrinsic or TA_VISIT_*), into the array destination. */
typedef struct { ta_binary64 source; uint32_t op, destination; } ta_own_visit;
bool ta_start_own_driver(ta_tinyscript_executor *state, ta_own_visit visit, uint32_t keys);
/* The hidden native OBJECT_REST: an object rest (14.3.3.3) from list, [source, excluded keys...], made
 * by the pattern; its result replaces the native call's window at base. */
typedef struct { ta_binary64 list; uint32_t base; bool truth_result; } ta_rest_call;
bool ta_object_rest(ta_tinyscript_executor *state, const ta_rest_call *call);
bool ta_visit_source_keys(ta_tinyscript_executor *state, ta_own_visit visit);
/* Object.values and Object.entries by visits (op), and what the call answers: the array's handle,
 * the array, or true (a call whose result is only tested). */
typedef enum { TA_VALUES_HANDLE, TA_VALUES_ARRAY, TA_VALUES_TRUE } ta_values_result;
typedef struct { uint32_t op; ta_values_result result; } ta_values_request;
bool ta_begin_values(ta_tinyscript_executor *state, ta_binary64 source, ta_values_request request);
bool ta_collect_own_value(ta_tinyscript_executor *state);
bool ta_own_test(ta_tinyscript_executor *state, unsigned method, ta_property_query query);

/* value.c */
bool ta_boolean_result(ta_tinyscript_executor *state);
bool ta_tagged_yield(const ta_tinyscript_executor *state);
/* ToPrimitive of a record value, in place. */
bool ta_record_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint);
/* Whether ToPrimitive of an array or a function calls a method of the program's (a Symbol.toPrimitive,
 * or a valueOf, toString or join that is not the built-in one): an operator then converts it on the
 * coercion driver's guest frame, as it does an ordinary object. An array's is too when one of its
 * elements' ToString is (ta_text_guest): its join, run on the element driver, converts it. */
bool ta_guest_conversion(const ta_tinyscript_executor *state, ta_binary64 value);
/* Whether ToString of a value can run guest code, looked at one level deep: a Proxy, an object whose
 * @@toPrimitive, toString or valueOf is the program's, an array or a function whose conversion
 * methods are, or an array that holds an object (its own join then decides for its elements). */
bool ta_text_guest(const ta_tinyscript_executor *state, ta_binary64 value);
/* Whether a dense array holds an element whose ToString can run guest code (ta_text_guest). */
bool ta_elements_text_guest(const ta_tinyscript_executor *state, const ta_array *array);
bool ta_loose_equal(ta_tinyscript_executor *state);
bool ta_value_relational(ta_tinyscript_executor *state);
bool ta_value_bits(ta_tinyscript_executor *state, ta_operands operands, uint8_t opcode);
bool ta_value_arithmetic(ta_tinyscript_executor *state);
bool ta_value_add(ta_tinyscript_executor *state);
bool ta_value_negate(ta_tinyscript_executor *state);
bool ta_value_update(ta_tinyscript_executor *state);

/* driver.c: native drivers (d-native-builtins, docs/native-drivers.md). A driver is a frame of
 * TA_DRIVER_SLOTS locals: local 0 its kind and step, the rest its operands. */
enum { TA_DRIVER_SLOTS = 8 };
typedef enum {
    TA_DRIVER_JOBS, TA_DRIVER_RESOLVE, TA_DRIVER_COPY, TA_DRIVER_VISIT, TA_DRIVER_ASYNC, TA_DRIVER_ASSIGN,
    TA_DRIVER_AWAIT, TA_DRIVER_ASYNC_GENERATOR, TA_DRIVER_PROMISE, TA_DRIVER_PROMISE_COMBINE, TA_DRIVER_ITERATE, TA_DRIVER_SORT, TA_DRIVER_JSON, TA_DRIVER_REPLACE, TA_DRIVER_REPLAY, TA_DRIVER_DISPOSE,
    TA_DRIVER_VISIT_ARRAYLIKE, /* TA_DRIVER_VISIT's steps for an Array method on a receiver C reads only as an array-like. */
    TA_DRIVER_LISTING,
    TA_DRIVER_EVENTS, /* An event's dispatch, each listener a call (events.c). */
    TA_DRIVER_SETLIKE, /* A Set method's custom set-like (setlike.c). */
    TA_DRIVER_ARRAY_STEP, /* An array iterator's step over a Proxy (array-step.c). */
    TA_DRIVER_REGEXP, /* A RegExp protocol method or the flags getter on a receiver that runs guest code (regexp-protocol.c). */
    TA_DRIVER_ZIP, /* Iterator.zip and zipKeyed, and their helper's next and return (zip.c). */
    TA_DRIVER_FROM_ASYNC, /* Array.fromAsync (from-async.c). */
    TA_DRIVER_SHADOW_REALM, /* ShadowRealm's evaluate and a WrappedFunction's call (shadow-realm.c). */
    TA_DRIVER_SPECIES, /* Array slice, splice, concat and flat, TypedArray subarray and ArrayBuffer slice when a step meets guest code (species.c). */
    TA_DRIVER_TYPED_FILL, /* A typed array's fill from an array-like whose elements run guest code (typed-fill.c). */
    TA_DRIVER_ELEMENTS, /* Array.prototype's element loops over a Proxy or index accessors (elements.c). */
    TA_DRIVER_KINDS
} ta_driver_kind;
typedef enum { TA_DRIVER_INPUT_STARTED, TA_DRIVER_INPUT_RETURNED, TA_DRIVER_INPUT_THREW } ta_driver_how;
/* How a driver resumes: its step, and the value its request returned or threw. */
typedef struct { uint8_t how; uint32_t step; ta_binary64 value; } ta_driver_input;
/* A driver's start: its kind, up to TA_DRIVER_SLOTS - 1 operands, and what its return does beyond
 * giving its value, as a frame's (ta_frame). */
typedef struct { uint8_t kind; const ta_binary64 *operands; uint32_t count; bool truth_result; uint8_t return_mode; } ta_driver_start_spec;
/* A call request: the callee, its receiver and arguments, and the step that takes its outcome. */
typedef struct { ta_binary64 callee, receiver; const ta_binary64 *arguments; uint32_t count, step; } ta_driver_call_spec;
/* Pushes a driver's frame; the run loop's next step starts it. */
bool ta_driver_start(ta_tinyscript_executor *state, const ta_driver_start_spec *spec);
/* Whether op is one of the driver function's instructions (ta_unreachable resumes it there). */
bool ta_driver_code_at(const ta_instruction *op);
/* Resumes the top driver at op, its resume instruction. */
bool ta_driver_resume(ta_tinyscript_executor *state, const ta_instruction *op);
/* A step's end: a request outstanding, whose outcome step takes. ta_driver_await marks it for a
 * request the kind starts itself (a frame, or a pending error the run loop answers on the stack). */
void ta_driver_await(ta_frame *driver, uint32_t step);
/* A step's end with no request: the run loop's next step runs step (a bounded scan's next part). */
void ta_driver_continue(ta_frame *driver, uint32_t step);
/* The kind a driver was started with, which its steps keep. */
ta_driver_kind ta_driver_kind_of(const ta_frame *driver);
/* A frame's driver step, the one it resumes at; false when the frame is no driver's. */
bool ta_driver_step_of(const ta_frame *frame, uint32_t *step);
bool ta_driver_call(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_call_spec *call);
bool ta_driver_construct(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_call_spec *call);
/* A step's end: the driver's value, as a frame's return (ta_leave_frame), or its throw. */
bool ta_driver_return(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value);
bool ta_driver_throw(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value);
/* Leaves the top frame with the value on the stack as its result (interpreter.c). */
bool ta_leave_frame(ta_tinyscript_executor *invocation);
/* The kinds' steps. */
bool ta_promise_jobs(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_resolve_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_async_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_await_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_async_generator_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_method_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_promise_combine_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* CopyDataProperties (own-property.c): an object spread of a proxy, an object rest that reads guest code,
 * and Object.assign with a proxy source (TA_DRIVER_ASSIGN). */
bool ta_copy_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_visit_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* visit.c: Array's callback methods as the driver TA_DRIVER_VISIT. A call of one, its receiver
 * already an object: the visitor mode (ta_visitor_modes), the callback, thisArg or a reduce's
 * initial value and whether it was given, the call's base and truth conversion. */
typedef struct { ta_binary64 list, callback, option; unsigned mode; uint32_t base; bool provided, truth_result, typed; } ta_visit_request;
/* Starts the driver when it takes the call (an array receiver, and %Array% as a map's or filter's
 * species): true in *started; else the guest visitor answers. A typed request is a call of one of
 * %TypedArray%.prototype's callback methods, which the driver always takes. */
bool ta_visit_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started);
/* The visitor mode of one of %TypedArray%.prototype's callback methods, or 0 for another native. */
unsigned ta_visit_typed_mode(uint32_t id);
/* %TypedArray%.from(source, mapfn, thisArg) with this as its constructor: on the visit driver unless
 * the native copies it (an intrinsic constructor, no mapfn, a source that is not an iterable other
 * than an array or a typed array). A constructor that is no constructor and a mapfn that is not
 * callable are TypeErrors before either. */
typedef struct { ta_binary64 constructor, source, mapfn, option; uint32_t base; bool truth_result; } ta_typed_from;
bool ta_visit_from_start(ta_tinyscript_executor *state, const ta_typed_from *from, bool *started);
/* %TypedArray%.prototype.slice: on the visit driver when its TypedArraySpeciesCreate is not the
 * intrinsic constructor by plain reads; else *started is false and the native copies. */
typedef struct { ta_binary64 receiver; ta_native_arguments args; uint32_t base; bool truth_result; } ta_typed_slice;
bool ta_visit_slice_start(ta_tinyscript_executor *state, const ta_typed_slice *slice, bool *started);
/* The same driver from a range the native already converted (ta_replay_slice): its species
 * constructor is read, called and checked, and the elements copied. */
bool ta_visit_slice_run(ta_tinyscript_executor *state, const ta_typed_slice *slice, ta_typed_range range);
/* URLSearchParams.prototype.forEach(callback, thisArg) on the visit driver: the receiver's list is
 * read again at each index, so pairs the callback adds or removes are seen. */
bool ta_visit_params_start(ta_tinyscript_executor *state, const ta_visit_request *request);
/* Array.prototype.flatMap(mapper, thisArg) on the visit driver (request's mode ignored), on the
 * terms of map's (an array or a plain array-like receiver, %Array% as its species); else *started is
 * false and the wider visitor's body answers. Each mapped array is spread one level into the result. */
bool ta_visit_flatmap_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started);
/* Map.prototype.forEach and Set.prototype.forEach (owner TA_MAP or TA_SET) on the visit driver: the
 * receiver, or the collection a subclass's instance boxes, is walked live, each entry's callback a
 * request unless it runs fast; the callback's third argument is the receiver. */
typedef struct { ta_binary64 receiver, callback, option; uint8_t owner; uint32_t base; bool truth_result; } ta_collection_visit;
bool ta_visit_collection_start(ta_tinyscript_executor *state, const ta_collection_visit *request);
/* getOrInsertComputed(key, callback) of Map and WeakMap (owner TA_MAP or TA_WEAK_MAP), option the
 * key: a present key's value is answered at once; a missing key's callback runs here when it runs
 * fast, else as the visit driver's request; its value is stored for the key and returned. */
bool ta_visit_compute_start(ta_tinyscript_executor *state, const ta_collection_visit *request);

/* visit.c: the iteration driver, TA_DRIVER_ITERATE. COLLECT returns an array of an
 * iterable's values (IteratorToList), TYPED a typed array of the type and prototype made of them, SET
 * and MAP add each value or entry to the target with its add or set (AddEntriesFromIterable),
 * GROUP_OBJECT and GROUP_MAP add each value to its group in the target, the null-prototype object or
 * the Map of Object.groupBy and Map.groupBy (GroupBy), JOIN joins Iterator.prototype.join's values,
 * INCLUDES answers Iterator.prototype.includes, and ENTRIES defines each entry as a data property of
 * the target, Object.fromEntries' object. method is an iterator method already read
 * (GetIteratorFromMethod), or undefined for GetIterator. */
typedef enum {
    TA_ITERATE_COLLECT = 1, TA_ITERATE_TYPED, TA_ITERATE_SET, TA_ITERATE_MAP, TA_ITERATE_PARAMS, TA_ITERATE_FOREACH, TA_ITERATE_SOME,
    TA_ITERATE_EVERY, TA_ITERATE_FIND, TA_ITERATE_REDUCE, TA_ITERATE_FROM, TA_ITERATE_WRAP_NEXT, TA_ITERATE_WRAP_RETURN, TA_ITERATE_ARRAY_FROM,
    TA_ITERATE_GROUP_OBJECT, TA_ITERATE_GROUP_MAP, TA_ITERATE_SUM, TA_ITERATE_JOIN, TA_ITERATE_INCLUDES, TA_ITERATE_ENTRIES,
    TA_ITERATE_LIST_FORMAT,
    TA_ITERATE_HELPER_MAKE, TA_ITERATE_HELPER_MAP, TA_ITERATE_HELPER_FILTER, TA_ITERATE_HELPER_TAKE, TA_ITERATE_HELPER_DROP,
    TA_ITERATE_HELPER_FLATMAP, TA_ITERATE_HELPER_CONCAT, TA_ITERATE_HELPER_RETURN, TA_ITERATE_HELPER_CHUNKS, TA_ITERATE_HELPER_WINDOWS,
    TA_ITERATE_CONCAT, TA_ITERATE_MODES
} ta_iterate_mode;
/* direct: iterable is an iterator record's iterator already (GetIteratorDirect); refused: the
 * iterable is closed with refusal, an error. prototype is the slot of TYPED's prototype, PARAMS'
 * new target, a method's counter or a helper's kind; callback a method's callback or a limit. */
typedef struct {
    ta_binary64 iterable, method, target, prototype, callback, refusal;
    unsigned mode;
    double type;
    bool direct, refused, truth_result;
} ta_iterate_request;
bool ta_iterate_start(ta_tinyscript_executor *state, const ta_iterate_request *request);
/* Iterator.prototype's methods and %IteratorHelperPrototype%'s next and return on the iteration
 * driver: the native's id, its frame (receiver, callee, arguments) and count. */
typedef struct { uint32_t id; const ta_binary64 *frame; uint32_t count, base; bool truth_result; } ta_iterator_method;
/* An error of a kind with a message, made as a value (an iterator's close rethrows it). */
typedef struct { uint32_t kind; const char *message; } ta_iterate_error;
bool ta_iterate_error_value(ta_tinyscript_executor *state, const ta_iterate_error *error, ta_binary64 *value);
/* zip.c: Iterator.zip and Iterator.zipKeyed on the driver TA_DRIVER_ZIP, which reads the options and
 * the iterables and makes an iterator helper; ta_zip_resume runs the helper's next or return, the
 * helper neither running nor completed. */
bool ta_zip_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_zip_resume(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_zip_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* from-async.c: Array.fromAsync on the driver TA_DRIVER_FROM_ASYNC, answering a promise that every abrupt
 * completion rejects; its awaits end the driver's run and promise jobs start it again. */
bool ta_from_async_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_from_async_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* species.c: Array.prototype.slice, splice, concat and flat, %TypedArray%.prototype.subarray and ArrayBuffer.prototype.slice (the native's id, its frame and count) on the driver
 * TA_DRIVER_SPECIES when the receiver, its species or an item to concat reads through guest code;
 * driven is false for every other call, which the array native answers. */
bool ta_species_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven);
/* elements.c: reverse, toReversed, with, toSpliced, copyWithin, fill, unshift, shift, push, includes,
 * indexOf and lastIndexOf on the driver TA_DRIVER_ELEMENTS when the receiver is a Proxy, or an index
 * accessor or a length getter can meet a step (driven); else the array native answers. */
bool ta_elements_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven);
/* Whether reading a record's or an array's elements and length can meet a getter of the program's:
 * a length getter, or an index accessor on it or its chain (elements.c; the species driver asks too). */
bool ta_elements_getters(ta_tinyscript_executor *state, ta_binary64 object, bool *guest);
/* join, toString or fill whose native refused guest code before running any: from its start on the
 * element driver. */
bool ta_elements_restart(ta_tinyscript_executor *state, const ta_iterator_method *call);
typedef struct { const ta_binary64 *frame; uint32_t count, base; bool construct, truth_result; } ta_locales_request;
bool ta_elements_locales_start(ta_tinyscript_executor *state, const ta_locales_request *request);
bool ta_elements_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_species_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_iterator_method_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* Array.from(items, mapfn, thisArg) with a constructor other than Array as this, on the iteration
 * driver: the frame and count as ta_iterator_method's (its id unused). */
bool ta_array_from_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_array_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* %TypedArray%.of whose this is a constructor other than a typed array's, on from's visit driver. */
bool ta_visit_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* Math.sumPrecise(items) on the iteration driver: items' iterator walked (a built-in one in C), each
 * value a Number added exactly in C, any other value a TypeError that closes the iterator. */
bool ta_sum_precise_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* Object.groupBy(items, callback) and Map.groupBy (id) on the iteration driver: items' iterator
 * walked, each value's callback a request, the groups made in C; the frame and count as above. */
bool ta_group_by_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_iterate_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* promise.c, for a native driver that awaits: a new %Promise%, pushed; FulfillPromise or
 * RejectPromise; and Await(value) from a driver that then ends its step. When value settles, a new
 * driver of kind starts at fulfilled or rejected with the first TA_DRIVER_SLOTS - 2 of operands and
 * the settled value as its last operand, from a promise job. *waiting is false when the reaction is
 * attached already; true when reading value's constructor or then needs guest code, a request
 * whose outcome step takes (returned: attached; threw: Await threw that). */
bool ta_promise_make(ta_tinyscript_executor *state);
/* Records an async request's settle, its promise's [resolve, reject], under its id (pending_requests). */
bool ta_pending_add(ta_tinyscript_executor *state, uint64_t id, ta_binary64 settle);
typedef struct { ta_binary64 promise, value; bool rejected; } ta_promise_conclusion;
bool ta_promise_conclude(ta_tinyscript_executor *state, const ta_promise_conclusion *conclusion);
typedef struct { ta_binary64 value; const ta_binary64 *operands; uint8_t kind; uint32_t fulfilled, rejected, step; bool *waiting; } ta_driver_await_spec;
bool ta_promise_await_driver(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_await_spec *spec);
/* disposable.c: DisposableStack.prototype's use and dispose, and AsyncDisposableStack.prototype's use and disposeAsync, the frame and count as ta_iterator_method's:
 * answered at once when no guest code can run, else on the driver TA_DRIVER_DISPOSE, which reads use's
 * @@dispose and calls dispose's methods, the last pushed first, as requests. */
bool ta_disposable_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_disposable_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* shadow-realm.c: ShadowRealm.prototype.evaluate and a WrappedFunction's call, the frame and count as
 * ta_iterator_method's, on the driver TA_DRIVER_SHADOW_REALM: the evaluation, each WrappedFunction's
 * reads of its target's length and name, and the target's call are requests. */
bool ta_shadow_realm_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_shadow_realm_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* events.c: EventTarget.prototype.dispatchEvent and AbortController.prototype.abort, the frame and
 * count as ta_iterator_method's: answered at once when the target has no listener, else on the
 * driver TA_DRIVER_EVENTS, which calls each listener as a request. */
bool ta_events_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_events_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* Get(object, key) in a driver's step: a plain property is read in C (VALUE, into *value); a getter
 * is called and a proxy or an exotic object is read through Reflect.get, each a request whose
 * outcome step takes (REQUESTED); FAILED with an error pending. */
typedef enum { TA_DRIVER_GET_FAILED, TA_DRIVER_GET_VALUE, TA_DRIVER_GET_REQUESTED } ta_driver_got;
typedef struct { ta_binary64 object, key; uint32_t step; ta_binary64 *value; } ta_driver_read;
ta_driver_got ta_driver_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_read *read);

/* visit.c: the sort driver, TA_DRIVER_SORT: %TypedArray%.prototype.sort and toSorted, and
 * Array.prototype.sort and toSorted, with a callable comparator (a stable merge sort whose
 * comparisons are requests). Not started (*started false) for a comparator that is not callable, or
 * for sort of a proxy: the native or the guest body answers. TA_SORT_ARRAYLIKE is sort of any other
 * receiver that is no plain array, whose reads and writes are requests. */
typedef enum { TA_SORT_TYPED = 1, TA_SORT_TYPED_COPY, TA_SORT_ARRAY, TA_SORT_ARRAY_COPY, TA_SORT_ARRAYLIKE, TA_SORT_MODES } ta_sort_mode;
typedef struct { ta_binary64 receiver, compare; unsigned mode; uint32_t base; bool truth_result; } ta_sort_request;
bool ta_sort_start(ta_tinyscript_executor *state, const ta_sort_request *request, bool *started);
bool ta_sort_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* listing.c: a proxy's own-property listings on the driver TA_DRIVER_LISTING, by kind (the
 * listing natives' order in native.c's ta_listing_kind). Started for every proxy (*started false
 * only for a value that is not one). */
typedef enum {
    TA_LISTING_KEYS, TA_LISTING_OWNKEYS, TA_LISTING_NAMES, TA_LISTING_SYMBOLS, TA_LISTING_DESCRIPTORS, TA_LISTING_DESCRIPTOR,
    TA_LISTING_VALUES, TA_LISTING_ENTRIES, TA_LISTING_SEAL, TA_LISTING_FREEZE, TA_LISTING_ISSEALED, TA_LISTING_ISFROZEN,
    TA_LISTING_DEFINE_PROPS, TA_LISTING_COMMIT,
    TA_LISTING_SET_PROTO, TA_LISTING_DEFINE_GETTER, TA_LISTING_DEFINE_SETTER,
    TA_LISTING_LOOKUP_GET, TA_LISTING_LOOKUP_SET, TA_LISTING_ISPROTOTYPEOF, TA_LISTING_SET_IGNORING_PROTO,
    TA_LISTING_INSTANCEOF, TA_LISTING_RECEIVER_SET, TA_LISTING_REPARENT, TA_LISTING_FORWARD
} ta_listing_mode;
/* RECEIVER_SET: OrdinarySet (10.1.9.2) of key and value from target's chain onto the proxy, whose
 * getOwnPropertyDescriptor or defineProperty trap runs (ta_set_property_on's ta_receiver_traps()).
 * REPARENT: the proxy's [[SetPrototypeOf]] of key, Object's (value true: the proxy, or a TypeError) or
 * Reflect's (a boolean). FORWARD: Reflect's method target (a number: its native) of key and value on
 * a proxy whose handler is a proxy. */
typedef struct { ta_binary64 proxy, key, value, target; unsigned kind; uint32_t base; bool truth_result; } ta_listing_request;
bool ta_listing_start(ta_tinyscript_executor *state, const ta_listing_request *request, bool *started);
bool ta_listing_commit_start(ta_tinyscript_executor *state, ta_binary64 log, uint32_t row);
bool ta_listing_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* setlike.c: Set.prototype's union to isDisjointFrom (call->id) with a set-like the C path
 * (ta_set_operation) did not take, on the driver TA_DRIVER_SETLIKE. */
bool ta_setlike_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_setlike_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* array-step.c: the steps of an array iterator's step over a Proxy (ta_array_step_start, builtin.h). */
bool ta_array_step_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
bool ta_typed_fill_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
typedef struct { const ta_typed_fill *fill; bool truth_result; } ta_typed_fill_request;
bool ta_typed_fill_start(ta_tinyscript_executor *state, const ta_typed_fill_request *request);
/* regexp-protocol.c: RegExp.prototype's protocol methods, its flags getter and the RegExp String Iterator's next, the
 * frame and count as ta_iterator_method's, on the driver TA_DRIVER_REGEXP where ta_regexp_protocol_plain says
 * a step runs guest code. */
/* The native call, and whether RegExp is constructed (with itself as the new target) rather than called. */
typedef struct { ta_iterator_method call; bool construct; } ta_regexp_guest_request;
bool ta_regexp_guest_start(ta_tinyscript_executor *state, const ta_regexp_guest_request *request);
bool ta_regexp_guest_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* visit.c: JSON.parse(text, reviver) with a callable reviver on the JSON driver,
 * TA_DRIVER_JSON: the text parsed, then InternalizeJSONProperty's walk, each reviver call a request.
 * The call's base and truth conversion as a frame's. */
typedef struct { ta_binary64 text, reviver; uint32_t base; bool truth_result; } ta_json_revive;
bool ta_json_revive_start(ta_tinyscript_executor *state, const ta_json_revive *request);
bool ta_json_revive_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* JSON.stringify(value, replacer, space) on the same driver once the native serializer met guest code
 * (a replacer function, a toJSON, an accessor, a proxy, a replacer array to read by Get, a Number or
 * String object as the space). */
typedef struct { ta_binary64 value, replacer, space; uint32_t base; bool truth_result; } ta_json_stringify;
bool ta_json_stringify_start(ta_tinyscript_executor *state, const ta_json_stringify *request);

/* visit.c: String.prototype.replace and replaceAll and RegExp.prototype[@@replace] whose replacement
 * is callable, on the replace driver, TA_DRIVER_REPLACE: the native's id, its frame (receiver,
 * callee, arguments) and count, the call's base and truth conversion. Not started (*started false)
 * where guest code would find the matches (ta_replace_matches). */
typedef struct { uint32_t id; const ta_binary64 *frame; uint32_t count, base; bool truth_result; } ta_replace_request;
bool ta_replace_start(ta_tinyscript_executor *state, const ta_replace_request *request, bool *started);
bool ta_replace_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);
/* native.c: the replay driver, which converts what a restartable native asked for on guest frames
 * and calls it again (d-native-coercion-replay). */
bool ta_replay_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* native.c */
bool ta_argument_length(ta_tinyscript_executor *state, bool checked);
/* The arguments past a generic entry's width, which its prologue takes once its count is past it
 * (d-call-overflow): the array handle the dispatch left for this frame. */
bool ta_take_overflow(ta_tinyscript_executor *state);
/* A native call's frame: the arguments it holds (width), whether a count follows them, whether it
 * constructs, whether a bound receiver lies below it, and whether the replay driver at the top
 * calls a restartable native again with its journal (d-native-coercion-replay). */
typedef struct { uint32_t width; bool counted, construct, has_receiver, replayed; } ta_native_frame;
bool ta_call_native(ta_tinyscript_executor *state, ta_native_frame shape);
bool ta_json_call(ta_tinyscript_executor *state, uint16_t intrinsic);
/* Finishes the native that paused (hot.pending), its result pushed as its call would have, or the
 * compile that paused without a resume object (ta_linked_resume). */
bool ta_native_resume(ta_tinyscript_executor *state);

/* Helpers only the run loop inlines. */

/* A primitive passed to its own conversion function already is the result.
 * Use the resolved function value: evaluating the argument may replace the
 * realm binding. All other calls enter the ordinary guest dispatcher. */
static inline bool ta_identity_conversion(ta_binary64 target, ta_binary64 arg)
{
    if (ta_tag_kind(target.bits) != TA_NATIVE) return false;
    switch ((uint32_t)target.bits) {
        case TA_NATIVE_GLOBAL_NUMBER: return ta_tag_kind(arg.bits) == TA_NUMBER;
        case TA_NATIVE_GLOBAL_BOOLEAN: return ta_tag_kind(arg.bits) == TA_BOOLEAN;
        case TA_NATIVE_GLOBAL_STRING: return ta_tag_kind(arg.bits) == TA_STRING;
        case TA_NATIVE_GLOBAL_BIGINT: return ta_tag_kind(arg.bits) == TA_BIGINT;
        default: return false;
    }
}

static inline ta_tinyscript_status ta_cbor_write_text(ta_writer *out, ta_bytes units)
{
    size_t n = 0;
    for (size_t i = 0; i < units.length;) {
        uint32_t cp = ta_next_codepoint(units, &i);
        if (cp >= 0xd800 && cp <= 0xdfff) return TA_TINYSCRIPT_UNSUPPORTED;
        unsigned width = cp < 128 ? 1 : cp < 2048 ? 2 : cp < 65536 ? 3 : 4;
        if (width > SIZE_MAX - n) return TA_TINYSCRIPT_LIMIT;
        n += width;
    }
    ta_cbor_head(out, TA_CBOR_TEXT, n);
    if (out->failed || !ta_string_utf8(units, out->output)) return TA_TINYSCRIPT_LIMIT;
    return TA_TINYSCRIPT_OK;
}

#endif
