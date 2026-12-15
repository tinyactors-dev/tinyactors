/* Private runtime interface: prepared modules, invocations and frames, and the functions only the
 * run loop and the heap share. The interface built-ins use, and the helpers everything inlines, are
 * builtin.h's; built-ins never include this header. */
#ifndef TA_TINYSCRIPT_RUNTIME_H
#define TA_TINYSCRIPT_RUNTIME_H

#include "builtin.h"
#include "heap.h"
#include "builtins-bc.h"
#include "sha256.h"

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
    /* A generic entry's frame is its receiver, its parameter lanes, the callee, new.target and the
     * argument count. Its register code keeps only the lanes it reads: the last dropped_lanes of its
     * type's are not in its frame, which has the callee right after the lanes it keeps (emit-bc.c).
     * width is the lanes a call fills, its type's count less four (0 for a function that is no generic
     * entry), and lanes the ones its frame keeps, width less dropped_lanes. At most
     * TA_SOURCE_PARAMETERS each, in the padding before local_types. */
    uint8_t dropped_lanes, lanes, width;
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
 * ta_prepare_module in the module's workspace and never changed after (d-image-heap). The slot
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

struct ta_tinyscript_program {
    /* The block ta_tinyscript_program_open took from the program request's allocator, which the
     * program lives in; owned_bytes 0 for a program in the caller's workspace. */
    ta_tinyscript_allocator owner;
    size_t owned_bytes;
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
    uint8_t callable_version; /* tinyscript.functions' version: 2, each callable with its argument reach. */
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
    /* Open-addressed function index+1 table over the exported functions' names (ta_export_hash),
     * which ta_find_export probes. */
    const uint32_t *export_index;
    uint32_t export_mask;
    int32_t length_offset; /* Offset of literal "length" in module->data, or -1 when absent. */
    uint8_t unbuilt_families; /* The intrinsic families its image leaves unbuilt (tinyscript.intrinsics). */
    bool families_known; /* It had a tinyscript.intrinsics section. */
    const ta_bytes *source_text; /* Sparse by guest slot, present only in debug images. */
    uint32_t dispatch;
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
    /* Set by ta_tinyscript_program_open: SHA-256 of the image's bytes, and a digest of the image
     * heap's structure (each handle's kind and brand, the well-known ids), which a session offload
     * records and its reload checks (offload.c). */
    ta_digest program_hash;
    uint64_t image_digest;
};

/* offload.c: a program's fingerprints, made as it opens from the image it was prepared from; and the
 * runtime ABI hash an offload of a session of it records. */
void ta_program_fingerprint(ta_tinyscript_module *module, ta_bytes image);
void ta_runtime_abi_hash(const ta_tinyscript_module *program, ta_digest *digest);
/* realm.c, for a reload: a session opened with copies of the request's input and of arguments, a u32
 * count then each as a u32 length and its bytes (little-endian, checked by the caller); whether a
 * session's input is the default; and the caches reset once its heap is filled. */
ta_tinyscript_status ta_session_open_owned(const ta_tinyscript_session_request *request, ta_bytes arguments,
                                           ta_tinyscript_session **session);
bool ta_input_is_default(const ta_tinyscript_executor *state);
/* linked.c, for an offload: code compiled at run time the running session links, as its compile key,
 * the linked image, where its literal references start, its data's length, its wrapper's first-line
 * shift, its functions' count and the guest realm its instance runs in. ta_linked_restore gives the
 * reloaded session an instance of it: its entry's (the cache's of the same key, the image prepared
 * at its own base when free, or compiled again from the key), whose literals start at *base. NULL
 * without a compile cache or room. */
typedef struct {
    const ta_tinyscript_module *module;
    ta_bytes key, image;
    uint32_t literal_base, data_length, first_line_shift, function_count;
    uint16_t guest_realm;
} ta_linked_bundle;
bool ta_linked_bundle_at(const ta_tinyscript_executor *state, uint32_t index, ta_linked_bundle *bundle);
/* OK with module the instance and base where its literals start; INVALID for an engine without a
 * compile cache or a bundle this build does not make so; LIMIT without room. */
typedef struct { const ta_tinyscript_module *module; uint32_t base; } ta_linked_restored;
ta_tinyscript_status ta_linked_restore(ta_tinyscript_executor *state, const ta_linked_bundle *bundle, ta_linked_restored *restored);
/* A session with guest realms runs on an engine whose compile cache is open, as ta_guest_realm_open
 * leaves it: OK once it is, INVALID for an engine without one, LIMIT without room. */
ta_tinyscript_status ta_linked_ready(ta_tinyscript_executor *state);
void ta_session_reloaded(ta_tinyscript_executor *state);
/* The engine's compile cache as a reload found it: no entry of it is trimmed while the reload runs.
 * Its end, kept or not (the reload failed and closed its session): the entries it made evicted,
 * the compiler it made released, the cache closed when it opened it; then trimmed to its ceiling. */
typedef struct { uint32_t serial, next_base; bool opened, compiler; } ta_linked_mark;
ta_linked_mark ta_linked_reload_begin(ta_tinyscript_executor *state);
void ta_linked_reload_end(ta_tinyscript_executor *state, ta_linked_mark mark, bool kept);
/* realm.c: the guest realms a session has (the program's among them), 0 for none. */
uint32_t ta_guest_realm_count(const ta_tinyscript_executor *state);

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
static const uint32_t TA_LINKED_FLAG = 0x80000000u; /* A closure's function: a linked image's table slot. */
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
    ta_tinyscript_compiler *compiler;
    uint8_t *compiler_space;
    size_t compiler_bytes;
    /* Entries are numbered as they are made; while a reload runs, those up to kept are not trimmed,
     * so a reload that fails takes away only what it made (ta_linked_reload_end). */
    uint32_t serial, kept;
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
/* SHA-256 of the built-ins' compiled image, written at build time (tools/compile-builtins.c): a
 * session offload's runtime ABI hash takes it in, so a library with other built-ins finds a blob
 * stale. TA_DIGEST_BYTES of them. */
extern const uint8_t *const ta_builtins_digest;
/* A closure of a built-in's function (builtins.c): its slot in the built-ins' table and how many cells
 * it captures; it records the running guest realm as its own. */
typedef struct { uint32_t slot, count; } ta_builtins_closure_spec;
bool ta_builtins_closure_new(ta_tinyscript_executor *state, const ta_builtins_closure_spec *spec);
static const uint32_t TA_BUILTINS_FLAG = 1u << 30; /* A closure's function: a slot of the built-ins' table. */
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
     * trap's mode (TA_TRAP_HAS to TA_TRAP_CONSTRUCT, ta_trap_return) converts the result, and a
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

/* The part of a running session's state outside ta_hot_state: zeroed on open/unkeep and copied as
 * one value when a session parks mid-run or swaps back in. Executor-owned fields (caches, host
 * hooks, allocators, frame storage) live outside this struct so adding a field cannot silently
 * inflate parked sessions or get rolled back on a swap. */
typedef struct {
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
    uint8_t *workspace_start, *workspace_end; /* The session's workspace. */
    uint32_t pages;
    size_t collect_below;
    uint32_t kept_head;
    bool host_globals;
    bool started;
    bool fresh; /* Opened, no call made: its first call keeps the session request's input. */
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
     * (the host protocol); zero when none is in flight. A session holding one parks whole. */
    uint32_t pending_requests;
    bool promise_draining; /* The promise driver runs below the export's kept outcome. */
    /* A rejection left unhandled, or a reported one handled, since the last turn's end: the promise
     * driver's end reports them (promise.c) before the call ends. */
    bool rejections_queued;
    /* The rejection tracker's array (promise.c) once the session looked it up or made it; 0 before,
     * and after a reload, which finds it again in the registry. */
    uint32_t rejection_tracker;
    /* A compile of a string the host is asked to allow (compiler.allow, linked.c): TA_VET_ASKED
     * while its request is parked, then TA_VET_ONCE or TA_VET_CACHE until the paused compile
     * resumes. compile_vet_failed: a ShadowRealm evaluate's failed array, marked if it is denied. */
    uint8_t compile_vet;
    uint32_t compile_vet_failed;
    uint32_t layout_head; /* Head of the session's live TA_OBJECT_LAYOUT list (list_next). */
    bool packed; /* Packed at its last park, not settled since: its overflow waits for the next park. */
    uint32_t fuel_credit; /* Partial fuel banked for an unsplit register instruction across runs. */
    ta_heap_overflow overflow;
} ta_session_rest;

/* The executor: the state the run loop and the built-ins work on. One per host thread; the sessions
 * that share it take turns. Its first part is the running session's state, made from the session's
 * record on entry (ta_enter): the part the inline helpers reach first (builtin.h), up to hot.fields,
 * then the session sub-struct. A session at rest keeps only ta_session_kept of it; one parked
 * mid-run keeps the whole part, with its live values and frames, in its own heap. The rest (the
 * field, key and layout caches, host hooks, the value stack and the frames) is the executor's, lent
 * to whichever session runs. */
struct ta_tinyscript_engine {
    ta_hot_state hot;
    ta_session_rest session;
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
    /* Where a built-in effect's frame (clock.now, random.next, console.write) is written: the
     * executor's, so parking a session, which writes above its heap's bump pointer, never overwrites
     * it. From the executor's workspace or its allocator, doubled as frames need, kept until it
     * closes; empty for an executor in a realm's workspace, whose frames go in the heap's gap. */
    ta_buffer effect_packet;
    /* The engine request's host packet and scratch, which every session on it writes request
     * frames and lays out CBOR in; a block of the allocator's when host_owned says so (bit 0 the
     * packet's, bit 1 the scratch's), released when the engine closes. */
    ta_buffer host_packet, host_scratch;
    uint8_t host_owned;
    /* The engine request's host hooks: HostPromiseRejectionTracker reported as promise.rejection
     * notifications (promise.c). Out of the session part, which every session's entry rewrites. */
    bool track_rejections;
    bool vet_compile; /* HostEnsureCanCompileStrings asked as compiler.allow requests (linked.c). */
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
    /* The executor's own workspace past it (ta_tinyscript_engine_open), which frames and locals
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
    return ta_frame_at(state, state->session.frame_count - 1);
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
    uint32_t index = state->session.frame_count;
    ta_binary64 *locals = state->local_top;
    if (__builtin_expect(index >= TA_FRAME_INLINE || (size_t)(state->local_end - locals) < width, 0)) {
        if ((size_t)(state->local_end - locals) < width && (locals = ta_grow_locals(state, width)) == NULL) return NULL;
        ta_frame *frame = index >= TA_FRAME_INLINE ? ta_grow_frames(state) : &state->frames[state->session.frame_count++];
        if (frame == NULL) return NULL;
        frame->locals = locals;
        frame->segment_end = state->local_end;
        state->local_top = locals + width;
        return frame;
    }
    state->session.frame_count = index + 1;
    ta_frame *frame = &state->frames[index];
    frame->locals = locals;
    frame->segment_end = state->local_end;
    state->local_top = locals + width;
    return frame;
}

/* Clears a new frame's roots from first and copies its constants in. The counts are read once:
 * a store into the frame could alias the function record, so a loop bound read through it is
 * reloaded on every slot and the loop is never vectorized. */
static inline __attribute__((always_inline)) void ta_fill_frame(ta_binary64 *locals, const ta_prepared_function *function,
                                                                uint32_t first)
{
    typedef struct { uint64_t words[4]; } ta_frame_block;
    uint32_t roots = function->root_count, count = function->constant_count;
    const double *source = function->constants;
    ta_binary64 *constants = locals + function->const_base;
    for (uint32_t k = first; k < roots; ++k) locals[k].bits = 0;
    uint32_t k = 0;
    for (; k + 4u <= count; k += 4u) {
        ta_frame_block block;
        __builtin_memcpy(&block, source + k, sizeof block);
        __builtin_memcpy(constants + k, &block, sizeof block);
    }
    for (; k < count; ++k) constants[k].number = source[k];
}

/* How a frame starts: where its code goes on, the generator whose body it runs (0 for none), where
 * its values start, and what its return does with the result (return_mode, truth_result). */
typedef struct {
    uint32_t position, generator, base;
    uint16_t realm; /* A bridge's: the guest realm its exit makes current again. */
    uint8_t return_mode;
    bool truth_result;
} ta_frame_start;

/* A new frame of function on top, its locals not yet written: the one place a frame's header is
 * written, and nothing writes it again. NULL as ta_push_frame's. */
static inline __attribute__((always_inline)) ta_frame *ta_new_frame(ta_tinyscript_executor *state, const ta_prepared_function *function,
                                                                    const ta_frame_start *start)
{
    ta_frame *frame = ta_push_frame(state, function->frame_width);
    if (__builtin_expect(frame == NULL, 0)) return NULL;
    frame->function = function;
    frame->position = start->position;
    frame->generator = start->generator; /* Beside position: one store writes both. */
    frame->truth_result = start->truth_result;
    frame->return_mode = start->return_mode;
    frame->value_base = start->base;
    frame->guest_realm = start->realm;
    return frame;
}

/* A call of a function value: the receiver, the callee, new.target (undefined for a call), and count
 * arguments: arguments[k], or arguments[registers[k]] when the caller names them by register. */
typedef struct {
    ta_binary64 receiver, callee, new_target;
    const ta_binary64 *arguments;
    const uint8_t *registers;
    uint32_t count;
    uint32_t base; /* Where the frame's values start: the value stack's top once it is entered. */
    uint8_t return_mode; /* What the return does with the result (TA_RETURN_PLAIN: gives it). */
    bool truth_result; /* The result is converted to a truth. */
    /* The callee is a value guest code holds (a call's, an accessor's, a trap's): in a guest realm a
     * bare native held so is the program realm's built-in, which runs there. A driver's own call
     * names the running realm's. */
    bool held;
} ta_call;

/* The generic entry's frame, the one place its layout is written: the receiver, the lanes the
 * function keeps (an argument each, undefined past the call's), the callee, new.target and the
 * argument count; then its other roots cleared and its constants. */
static inline __attribute__((always_inline)) void ta_enter_locals(ta_binary64 *locals, const ta_prepared_function *function,
                                                                  const ta_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    uint32_t lanes = function->lanes, copied = call->count < lanes ? call->count : lanes;
    locals[0] = call->receiver;
    if (call->registers) for (uint32_t k = 0; k < copied; ++k) locals[1u + k] = call->arguments[call->registers[k]];
    else for (uint32_t k = 0; k < copied; ++k) locals[1u + k] = call->arguments[k];
    for (uint32_t k = copied; k < lanes; ++k) locals[1u + k] = undefined;
    locals[lanes + 1u] = call->callee;
    locals[lanes + 2u] = call->new_target;
    locals[lanes + 3u].number = (double)call->count;
    ta_fill_frame(locals, function, lanes + 4u);
}

/* Enters function's frame for call: every call of a guest function's generic entry starts here.
 * NULL as ta_push_frame's, with nothing written. */
static inline __attribute__((always_inline)) ta_frame *ta_enter_frame(ta_tinyscript_executor *state,
                                                                      const ta_prepared_function *function, const ta_call *call)
{
    ta_frame *frame = ta_new_frame(state, function, &(ta_frame_start){.base = call->base, .return_mode = call->return_mode,
                                                                      .truth_result = call->truth_result});
    if (__builtin_expect(frame != NULL, 1)) {
        ta_enter_locals(frame->locals, function, call);
        state->hot.value_count = call->base;
    }
    return frame;
}

/* A call by a function's WebAssembly parameters, the value stack's top as its type has them: the
 * stack machine's (ta_step), and a WebAssembly host's that hands a suspending function over
 * (tools/wasm-runtime). A generic entry's parameters are the call they stand for (ta_enter_frame),
 * any other's its first locals (ta_enter_direct). False when the frames are spent. */
bool ta_enter_parameters(ta_tinyscript_executor *state, const ta_prepared_function *function);

/* A call of a function its caller names (a direct call's callee, a built-in's entry, an image's
 * main): its count arguments are its first locals, values[k], or values[registers[k]]. */
typedef struct {
    const ta_binary64 *values;
    const uint8_t *registers;
    uint32_t count;
    uint32_t base; /* Where the frame's values start: the value stack's top once it is entered. */
} ta_direct_entry;

/* Enters function's frame for a direct call, the one place that layout is written. NULL as
 * ta_push_frame's, with nothing written. */
static inline __attribute__((always_inline)) ta_frame *ta_enter_direct(ta_tinyscript_executor *state,
                                                                       const ta_prepared_function *function, const ta_direct_entry *call)
{
    ta_frame *frame = ta_new_frame(state, function, &(ta_frame_start){.base = call->base});
    if (__builtin_expect(frame != NULL, 1)) {
        ta_binary64 *locals = frame->locals;
        if (call->registers) for (uint32_t k = 0; k < call->count; ++k) locals[k] = call->values[call->registers[k]];
        else for (uint32_t k = 0; k < call->count; ++k) locals[k] = call->values[k];
        ta_fill_frame(locals, function, call->count);
        state->hot.value_count = call->base;
    }
    return frame;
}

/* Leaves the top frame: its locals are the next frame's to take. */
static inline const ta_frame *ta_pop_frame(ta_tinyscript_executor *state)
{
    const ta_frame *frame = ta_frame_at(state, --state->session.frame_count);
    state->local_top = frame->locals;
    state->local_end = frame->segment_end;
    return frame;
}

/* Leaves every frame from depth up (frame_count becomes depth). */
static inline void ta_cut_frames(ta_tinyscript_executor *state, uint32_t depth)
{
    if (depth >= state->session.frame_count) return;
    const ta_frame *frame = ta_frame_at(state, depth);
    state->local_top = frame->locals;
    state->local_end = frame->segment_end;
    state->session.frame_count = depth;
}

/* No frames: the locals start at the inline segment again. */
static inline void ta_clear_frames(ta_tinyscript_executor *state)
{
    state->session.frame_count = 0;
    state->local_top = state->local_inline;
    state->local_end = state->local_inline + TA_LOCAL_INLINE;
}
/* The chunks back to the allocator (ta_tinyscript_engine_close). */
void ta_release_frames(ta_tinyscript_executor *state);

enum {
    TA_SESSION_HOT_BYTES = offsetof(ta_hot_state, fields),
};
_Static_assert(
    offsetof(ta_hot_state, fields) >= offsetof(ta_hot_state, image_count) + sizeof(((ta_hot_state *)0)->image_count) &&
    offsetof(ta_hot_state, fields) - (offsetof(ta_hot_state, image_count) + sizeof(((ta_hot_state *)0)->image_count)) < _Alignof(ta_field_read),
    "TA_SESSION_HOT_BYTES expects image_count directly before fields");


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
    /* The collections of a running heap whose gap was spent since it was last packed: each doubles
     * the next gap, up to TA_HEAP_PRESSED_GROWTH times (ta_heap_settle). In the record's padding. */
    uint8_t pressed_runs;
    /* A run of this session moved its main block to make room for handles (ta_spill_relocate):
     * each pack to its live bytes keeps TA_HEAP_PACK_FREE_HANDLES free handles. In the padding. */
    bool spare_handles;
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
    uint32_t nonextensible_natives, iterator_result_layout, overrides, layout_head, read_only_mask;
    uint8_t status, result_type, flags;
    bool parked_block : 1; /* The full state lies in a block of the allocator's (parked_at). */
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
struct ta_tinyscript_session {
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
/* A collection that is not a park's leaves a heap below TA_HEAP_PACK_HEADROOM_MIN at least this
 * spare: with live / 2 alone, a session of a few hundred live bytes that takes events one after
 * another collected at almost every event, its gap down to TA_HEAP_MINIMUM_FREE after one. Only the
 * running session holds it: its park packs such a heap to its live bytes (ta_pack_parked). */
enum { TA_HEAP_ACTIVE_SPARE = 4096 };
/* A running heap that spends its gap again doubles its spare at most this many times, and not past
 * this many bytes (ta_heap_settle; the park packs it again). */
enum { TA_HEAP_PRESSED_GROWTH = 4, TA_HEAP_PRESSED_GAP = 4 << 20 };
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
/* The free handles a heap packed to its live bytes keeps once a run of its session needed room for
 * handles (spare_handles): the next run's new values take them rather than a new main block, as a
 * session whose events replace its _event does. Dead handles are kept before new ones are made. */
enum { TA_HEAP_PACK_FREE_HANDLES = 2 };

/* Whether a cached layout_fields entry is valid: literal layouts hold across the module's
 * sessions, while session layouts hold in their layout_epoch. Under TA_DEBUG_CACHE_ORACLE every
 * cache lookup misses so cached runs can be checked against an uncached oracle. */
static inline bool ta_layout_entry_valid(const ta_tinyscript_executor *state, uint32_t identity, uint32_t epoch)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)state;
    (void)identity;
    (void)epoch;
    return false;
#else
    return ta_literal_layout(identity) || epoch == state->layout_epoch;
#endif
}

/* Whether a cached native_fields entry is valid: own entries (epoch 0) hold until builtins are
 * patched, inherited ones in their field_epoch. Always false under TA_DEBUG_CACHE_ORACLE. */
static inline bool ta_native_field_valid(const ta_tinyscript_executor *state, uint32_t epoch)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)state;
    (void)epoch;
    return false;
#else
    return epoch == 0 || epoch == state->hot.field_epoch;
#endif
}

#ifdef TA_DEBUG_CACHE_ORACLE
/* O(1) per-instruction invalidation for the cache-equivalence oracle: advances field, program and
 * layout epochs and clears hot.fields so no inline or epoch-keyed cache entry survives a step. */
static inline void ta_oracle_invalidate_step(ta_tinyscript_executor *state)
{
    ta_invalidate_fields(state);
    ta_new_program_epoch(state);
    if (++state->layout_epoch == 0) {
        ta_zero(state->layout_fields, sizeof state->layout_fields);
        ta_zero(state->image_overrides, sizeof state->image_overrides);
        state->layout_epoch = 1;
    }
}
#endif

/* At a safe point (no built-in holds a pointer into the heap): settle a heap from the allocator whose
 * gap fell below its threshold or that took overflow blocks. */
bool ta_heap_settle(ta_tinyscript_executor *state);
static inline __attribute__((always_inline)) void ta_heap_safe_point(ta_tinyscript_executor *state)
{
    if (__builtin_expect(state->hot.managed.spill != NULL, 0) &&
        state->hot.managed.capacity - state->hot.managed.used < state->session.collect_below)
        ta_heap_settle(state);
}

/* The executor running `session`, which it swaps in first; NULL when the executor's current
 * session could not park its live frames: the entry points answer INVALID, since no larger buffer
 * helps (a session in a caller's workspace never parks). ta_swap_in returns at once for the current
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
/* A linked image beside one program: the program's session state and the image's code. */
struct ta_linked_instance {
    ta_tinyscript_module module; /* First: a running instance is the invocation's module. */
    ta_linked_instance *next;
    ta_linked_entry *entry;
    const ta_tinyscript_module *program;
    uint32_t links;
    uint16_t guest_realm; /* The guest realm its code runs in (p4-realms): its calls switch to it. */
    uint32_t session_links; /* During a collection: how many of the running session's links name it. */
    bool seen; /* Found by the running session's last collection. */
};

/* One compiled source: its block holds this header, the key, the image and the prepared module. */
struct ta_linked_entry {
    ta_linked_entry *next;
    size_t bytes;
    ta_bytes key;
    ta_bytes image; /* The linked image the module was prepared from, which an offload bundles. */
    const ta_tinyscript_module *module;
    const ta_prepared_function *main;
    ta_linked_instance *instances; /* None: no session holds it, and it may be evicted. */
    uint32_t literal_base;
    uint32_t first_line_shift; /* The wrapper's text before the source on its first line (positions). */
    uint32_t serial; /* Its number in the order entries are made (ta_linked_cache.kept). */
};

/* A linked closure's instance: its last two cells, past count, hold the pointer. */
static inline ta_linked_instance *ta_linked_closure_instance(const ta_closure *closure)
{
    if (!(closure->function & TA_LINKED_FLAG) || closure->capacity < 2) return NULL;
    uint64_t bits = closure->cells[closure->capacity - 2] | (uint64_t)closure->cells[closure->capacity - 1] << 32;
    return (ta_linked_instance *)(uintptr_t)bits;
}

/* callable.c: what a function value is, read once by whoever calls, inspects or prints it. function
 * is NULL for a value no guest code stands behind. A program's function (program), a bound function
 * and a callable Proxy among them through the program's forwarding slot, runs in the program; a
 * closure of code compiled at run time or of a built-in runs in its own module and in the guest
 * realm that made it. name is its name's literal reference and source its text when its image keeps it. */
enum {
    TA_CALLEE_NONE, /* No function value, or a closure still being made. */
    TA_CALLEE_PROGRAM, TA_CALLEE_LINKED, TA_CALLEE_BUILTIN, /* Guest code: function, module and realm say whose. */
    TA_CALLEE_BOUND, TA_CALLEE_PROXY, /* A bound function, a callable Proxy: they forward. */
    TA_CALLEE_NATIVE,
};
typedef struct {
    const ta_prepared_function *function;
    const ta_tinyscript_module *module;
    uint32_t realm, name;
    ta_bytes source;
    uint8_t kind;
} ta_callee;
ta_callee ta_callee_of(const ta_tinyscript_executor *state, ta_binary64 value);
/* The bridge frame a call or a resume pushes when the callee's module is not the running one (it
 * gives the running module back when the callee leaves, with its truth result). */
typedef struct {
    uint32_t base; /* Where the result goes: the value stack's top once the bridge is left. */
    uint8_t return_mode;
    bool truth_result;
    ta_binary64 box; /* What the bridge does to the result (TA_LINKED_BOX_...), or a realm native; zero: nothing. */
} ta_bridge;
bool ta_linked_bridge(ta_tinyscript_executor *state, const ta_bridge *bridge);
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
    if (__builtin_expect(state->session.guest_realm != 0, 0)) ta_guest_realm_switch(state, 0);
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
 * the stack: compile_source's; it compiles now, whatever the run's fuel. */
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
/* Throws value from the top frame's current call, as a guest throw there would: a host's thrown
 * reply (d-thrown-reply). False when no handler takes it (the status is then THROWN). */
bool ta_throw_value(ta_tinyscript_executor *state, ta_binary64 value);
bool ta_enter_export(ta_tinyscript_executor *state, const ta_prepared_function *fn);
/* An exported function by name, through the module's export index; NULL for none. */
const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name);
/* An export name's slot in the export index before probing (FNV-1a). */
static inline uint32_t ta_export_hash(ta_bytes name)
{
    uint32_t hash = UINT32_C(2166136261);
    for (size_t i = 0; i < name.length; ++i) hash = (hash ^ name.data[i]) * UINT32_C(16777619);
    return hash;
}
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
/* shared: a SharedArrayBuffer may be written, as the host protocol's shared tag (a request's
 * arguments); the slot and result readers leave it false, so they refuse one (d-shared-memory). */
typedef struct { ta_binary64 value; ta_buffer scratch; bool shared; bool counting; /* ta_writer's */ } ta_cbor_export;
/* compiler.allow's state on the executor (compile_vet): none; asked, its request parked; allowed
 * once; allowed and cached for the session (linked.c). */
enum { TA_VET_NONE, TA_VET_ASKED, TA_VET_ONCE, TA_VET_CACHE };
/* linked.c: the stack slots a parked compile holds (its operands and what its caller put below
 * them), which a denial drops; and the session's cached approvals forgotten, as a reload does. */
uint32_t ta_compile_vet_operands(const ta_tinyscript_executor *state);
void ta_compile_vets_forget(ta_tinyscript_executor *state);
/* The string a thrown object has, or inherits, under a fixed key (its name, its message), without
 * running guest code: its UTF-16 units in view, empty when none. */
typedef struct { ta_binary64 thrown; int32_t field; } ta_exception_part;
void ta_exception_text(const ta_tinyscript_executor *state, ta_exception_part part, ta_string_view *view);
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
 * value as given); the result or a placeholder is pushed and a call of builtins/proxy.ts planned into
 * call, which is NULL when a built-in reaches the proxy (its target answers where no trap would run). */
typedef struct { uint32_t intrinsic; ta_binary64 proxy, name, value, receiver; } ta_proxy_request;
bool ta_proxy_access(ta_tinyscript_executor *state, const ta_proxy_request *request, ta_accessor_call *call);
/* delete of a Proxy's property in guest code: the deleteProperty trap, or the target's. */
bool ta_proxy_delete(ta_tinyscript_executor *state, ta_binary64 proxy, ta_binary64 name);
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
/* The hidden native OBJECT_REST: an object rest (14.3.3.3) from list, [source, excluded keys...], made
 * by the pattern; its result replaces the native call's window at base. */
typedef struct { ta_binary64 list; uint32_t base; bool truth_result; } ta_rest_call;
bool ta_object_rest(ta_tinyscript_executor *state, const ta_rest_call *call);
/* Object.assign's sources from the first, while each is null, undefined or a record whose own
 * properties are data properties with string keys, each written to the target record as
 * ta_record_write_plain writes it; done counts the sources copied. It stops at a source it cannot
 * copy so, or at a write it leaves to [[Set]]: [[Set]] copies that source again, and the rest. */
typedef struct { ta_binary64 target; ta_native_arguments sources; uint32_t done; } ta_assign_copy;
bool ta_assign_data_properties(ta_tinyscript_executor *state, ta_assign_copy *copy);
bool ta_own_test(ta_tinyscript_executor *state, unsigned method, ta_property_query query);

/* value.c */
bool ta_boolean_result(ta_tinyscript_executor *state);
bool ta_tagged_yield(const ta_tinyscript_executor *state);
/* ToPrimitive of a record value, in place. */
bool ta_record_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint);
/* Whether ToPrimitive of an array or a function calls a method of the program's (a Symbol.toPrimitive,
 * or a valueOf, toString or join that is not the built-in one): an operator then converts it on the
 * built-ins' guest frame (objCoerce), as it does an ordinary object. An array's is too when one of its
 * elements' ToString is (ta_text_guest): its join, run on the element driver, converts it. */
bool ta_guest_conversion(const ta_tinyscript_executor *state, ta_binary64 value);
/* Whether a dense array holds an element whose ToString can run guest code (ta_text_guest). */
bool ta_elements_text_guest(const ta_tinyscript_executor *state, const ta_array *array);
bool ta_loose_equal(ta_tinyscript_executor *state);
bool ta_value_relational(ta_tinyscript_executor *state);
bool ta_value_bits(ta_tinyscript_executor *state, ta_operands operands, uint8_t opcode);
bool ta_value_arithmetic(ta_tinyscript_executor *state);
bool ta_value_add(ta_tinyscript_executor *state);
bool ta_value_negate(ta_tinyscript_executor *state);
bool ta_value_update(ta_tinyscript_executor *state);

/* driver.c: the VM scheduler's drivers (docs/native-drivers.md). A driver is a frame of
 * TA_DRIVER_SLOTS locals: local 0 its kind and step, the rest its operands. Every other built-in
 * that runs guest code is bytecode (builtins/, ta_call_builtin_bc). */
enum { TA_DRIVER_SLOTS = 8 };
typedef enum {
    TA_DRIVER_JOBS, /* The promise job loop (promise.c). */
    TA_DRIVER_RESOLVE, /* A promise resolved with an object: its then read and called (promise.c). */
    TA_DRIVER_ASYNC, /* An async function's body (promise.c). */
    TA_DRIVER_AWAIT, /* An await on a thenable (promise.c). */
    TA_DRIVER_ASYNC_GENERATOR, /* An async generator's queue (promise.c). */
    TA_DRIVER_REPLAY, /* A restartable native whose coercion ran guest code, started again (native.c). */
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

/* visit-fast.c: Array's and %TypedArray%.prototype's callback methods. A call of one, its receiver
 * already an object: the visitor mode (ta_visitor_modes), the callback, thisArg or a reduce's
 * initial value and whether it was given, the call's base and truth conversion. */
typedef struct { ta_binary64 list, callback, option; unsigned mode; uint32_t base; bool provided, truth_result, typed; } ta_visit_request;
/* Answers the call (true in *started): a dense array's or a typed array's loop with a fast callback
 * in C, the rest of it or any other in bytecode (arrVisit, taVisit). A mode it does not know leaves
 * *started false. */
bool ta_visit_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started);
/* The visitor mode of one of %TypedArray%.prototype's callback methods, or 0 for another native. */
unsigned ta_visit_typed_mode(uint32_t id);
/* %TypedArray%.from(source, mapfn, thisArg) with this as its constructor: taFrom in bytecode unless
 * the native copies it (an intrinsic constructor, no mapfn, a source that is not an iterable other
 * than an array or a typed array). A constructor that is no constructor and a mapfn that is not
 * callable are TypeErrors before either. */
typedef struct { ta_binary64 constructor, source, mapfn, option; uint32_t base; bool truth_result; } ta_typed_from;
bool ta_visit_from_start(ta_tinyscript_executor *state, const ta_typed_from *from, bool *started);
/* %TypedArray%.prototype.slice: taSlice in bytecode when its TypedArraySpeciesCreate is not the
 * intrinsic constructor by plain reads; else *started is false and the native copies. */
typedef struct { ta_binary64 receiver; ta_native_arguments args; uint32_t base; bool truth_result; } ta_typed_slice;
bool ta_visit_slice_start(ta_tinyscript_executor *state, const ta_typed_slice *slice, bool *started);
/* taSlice from a range the native already converted (ta_replay_slice): its species constructor
 * is read, called and checked, and the elements copied. */
bool ta_visit_slice_run(ta_tinyscript_executor *state, const ta_typed_slice *slice, ta_typed_range range);
/* Array.prototype.flatMap(mapper, thisArg) as arrVisit in bytecode (request's mode ignored). */
bool ta_visit_flatmap_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started);
/* Map.prototype.forEach and Set.prototype.forEach (owner TA_MAP or TA_SET): the receiver, or the
 * collection a subclass's instance boxes, is walked live, each entry's callback run here while it
 * runs fast, the rest collForEach in bytecode; the callback's third argument is the receiver. */
typedef struct { ta_binary64 receiver, callback, option; uint8_t owner; uint32_t base; bool truth_result; } ta_collection_visit;
bool ta_visit_collection_start(ta_tinyscript_executor *state, const ta_collection_visit *request);
/* getOrInsertComputed(key, callback) of Map and WeakMap (owner TA_MAP or TA_WEAK_MAP), option the
 * key: a present key's value is answered at once; a missing key's callback runs here when it runs
 * fast, else in bytecode (collCompute); its value is stored for the key and returned. */
bool ta_visit_compute_start(ta_tinyscript_executor *state, const ta_collection_visit *request);

/* A native call handed to a start function: the native's id, its frame (receiver, callee,
 * arguments) and count. */
typedef struct { uint32_t id; const ta_binary64 *frame; uint32_t count, base; bool truth_result; } ta_iterator_method;
/* array-guest.c: Array.prototype.slice, splice, concat and flat, %TypedArray%.prototype.subarray and
 * ArrayBuffer.prototype.slice (the native's id, its frame and count) as arrSpecies or taView in
 * bytecode when the receiver, its species or an item to concat reads through guest code; driven is
 * false for every other call, which the native answers. */
bool ta_species_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven);
/* array-guest.c: reverse, toReversed, with, toSpliced, copyWithin, fill, unshift, shift, push, includes,
 * indexOf and lastIndexOf as arrElements in bytecode when the receiver is a Proxy, or an index
 * accessor or a length getter can meet a step (driven); else the array native answers. */
bool ta_elements_start(ta_tinyscript_executor *state, const ta_iterator_method *call, bool *driven);
/* Whether reading a record's or an array's elements and length can meet a getter of the program's:
 * a length getter, or an index accessor on it or its chain (array-guest.c). */
bool ta_elements_getters(ta_tinyscript_executor *state, ta_binary64 object, bool *guest);
/* join, toString or fill whose native refused guest code before running any: from its start on the
 * element driver. */
bool ta_elements_restart(ta_tinyscript_executor *state, const ta_iterator_method *call);
typedef struct { const ta_binary64 *frame; uint32_t count, base; bool construct, truth_result; } ta_locales_request;
bool ta_elements_locales_start(ta_tinyscript_executor *state, const ta_locales_request *request);
bool ta_iterator_method_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* iterator-guest.c: Array.from(items, mapfn, thisArg) when C does not walk the items, as arrFrom in
 * bytecode; Array.of with another constructor as this, as arrOf. */
bool ta_array_from_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_array_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* %TypedArray%.of whose this is a constructor of the program's, or whose items convert, as taOf. */
bool ta_visit_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* Math.sumPrecise(items) as iterSum in bytecode: each value a Number, the exact sum math_sum_list's
 * in C; any other value a TypeError that closes the iterator. */
bool ta_sum_precise_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* Object.groupBy(items, callback) and Map.groupBy (id) as iterGroupBy in bytecode, into a target
 * made in C; each group found or made by coll_group. */
bool ta_group_by_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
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
/* shadow-realm.c: ShadowRealm.prototype.evaluate and importValue and a WrappedFunction's call, the
 * frame and count as ta_iterator_method's: the receiver checked, then builtins/shadow-realm.ts. */
bool ta_shadow_realm_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
/* events.c: EventTarget.prototype.dispatchEvent and AbortController.prototype.abort, the frame and
 * count as ta_iterator_method's: answered at once when the target has no listener, else in
 * builtins/web.ts (webDispatch, webAbort), whose leaves are ta_events_intrinsic's. */
bool ta_events_start(ta_tinyscript_executor *state, const ta_iterator_method *call);
bool ta_events_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* events.c: a Web platform native whose arguments builtins/web.ts converts where C met guest
 * code reading them (ta_web_kind gives its kind, or -1), and forEach, dispatchEvent and abort,
 * which builtins/web.ts runs: the call's frame and count as ta_iterator_method's, and whether it
 * constructs (its new target is frame[0]). */
typedef struct { ta_iterator_method call; bool construct; } ta_web_request;
int ta_web_kind(uint32_t id, bool construct);
bool ta_web_start(ta_tinyscript_executor *state, const ta_web_request *request);

/* visit-fast.c: %TypedArray%.prototype.sort and toSorted with a callable comparator, and
 * Array.prototype.sort and toSorted with one or over a receiver whose reads or ToString meet guest
 * code, as arrSort in builtins/array.ts (*started true); else the native sorts. */
typedef enum { TA_SORT_TYPED = 1, TA_SORT_TYPED_COPY, TA_SORT_ARRAY, TA_SORT_ARRAY_COPY, TA_SORT_MODES } ta_sort_mode;
typedef struct { ta_binary64 receiver, compare; unsigned mode; uint32_t base; bool truth_result; } ta_sort_request;
bool ta_sort_start(ta_tinyscript_executor *state, const ta_sort_request *request, bool *started);

/* native.c: the replay driver, which converts what a restartable native asked for on guest frames
 * and calls it again (d-native-coercion-replay). */
bool ta_replay_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

/* native.c */
bool ta_argument_length(ta_tinyscript_executor *state, bool checked);
/* A call's arguments made to fit fn's generic entry, before ta_enter_frame: with more than its width,
 * a function that reads only its formals gets those it reads, and one that reads its arguments or a
 * rest parameter takes the rest in its prologue, from an array made here unless the caller made it
 * (d-call-overflow). The arguments lie on the value stack, below its top. */
bool ta_fit_call(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_call *call);
/* The call of a function value, the one way C makes it: the callee decoded (ta_callee_of), a guest
 * function's frame entered, behind a bridge when its module or guest realm is not the running one,
 * or a native, a bound function or a Proxy run in a call window. The arguments lie on the value
 * stack, at or above the call's base, or are no heap values. True with the frame entered, the code
 * that returns to it not yet run, or with the result on the value stack at the call's base. */
bool ta_call_value(ta_tinyscript_executor *state, const ta_call *call);
/* The call handed to a host that runs the program's functions itself (external_call), as the generic
 * entry's WebAssembly parameters above the value stack's top. False when the host declines, the stack
 * as it was. True when it ran the function: its result is the stack's top at the call's base, or it
 * failed as an intrinsic does (pending_error, or a status other than YIELD). */
bool ta_call_external(ta_tinyscript_executor *state, const ta_prepared_function *fn, const ta_call *call);
/* The arguments past a generic entry's width, which its prologue takes once its count is past it
 * (d-call-overflow): the array handle the dispatch left for this frame. */
bool ta_take_overflow(ta_tinyscript_executor *state);
/* A native call's frame: the arguments it holds (width), whether a count follows them, whether it
 * constructs, whether a bound receiver lies below it, whether the replay driver at the top
 * calls a restartable native again with its journal (d-native-coercion-replay), and whether the
 * callee is a value the running code holds (a call or new instruction's): in a guest realm, a bare
 * native held so is the program realm's built-in, which runs there (ta_call_native). A built-in's
 * own call of a native, a driver's or a replay's, names the running realm's. */
typedef struct { uint32_t width; bool counted, construct, has_receiver, replayed, held; } ta_native_frame;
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
    if (!out->failed && n <= out->output->capacity - out->output->length) {
        (void)ta_string_utf8(units, out->output); /* n bytes, which fit. */
        return TA_TINYSCRIPT_OK;
    }
    /* A write that fails (the writer failed, or n does not fit), which a counting buffer counts. */
    ta_write(out, (ta_bytes){NULL, n});
    return ta_writer_full(out) ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

#endif
