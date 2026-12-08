#ifndef TA_TINYSCRIPT_H
#define TA_TINYSCRIPT_H

#include <stddef.h>
#include <stdint.h>

typedef struct { const uint8_t *data; size_t length; } ta_tinyscript_bytes;
typedef struct { uint8_t *data; size_t capacity; size_t length; } ta_tinyscript_buffer;

typedef enum {
    TA_TINYSCRIPT_OK,
    TA_TINYSCRIPT_INVALID,
    TA_TINYSCRIPT_UNSUPPORTED,
    TA_TINYSCRIPT_LIMIT,
    TA_TINYSCRIPT_TRAP,
    TA_TINYSCRIPT_YIELD,
    TA_TINYSCRIPT_EFFECT,
    TA_TINYSCRIPT_DONE,
    TA_TINYSCRIPT_SUSPENDED,
    TA_TINYSCRIPT_THROWN,
    /* Host protocol version 2 only: the run paused to hand out a one-way notification (outcome.request
     * 0) or an async request's frame (outcome.request its id). Read or copy outcome.message and run
     * again; no reply answers it. */
    TA_TINYSCRIPT_NOTIFY,
    /* A resumable compile (ta_tinyscript_compile_run) handed out every request of its round and waits
     * for answers: give them with ta_tinyscript_compile_reply, then run again. A realm's module
     * start whose top-level await waits on an async request (a timer.set, a fetch) stops with it
     * too: answer one of its outstanding requests with ta_tinyscript_reply, then run again. */
    TA_TINYSCRIPT_WAITING,
} ta_tinyscript_status;

typedef struct {
    const char *message;
    uint32_t source;
    uint32_t offset;
    /* The source's name, which source cannot be mapped back to: it also counts sources the compiler
     * adds itself. Borrowed until the workspace is reused; empty when there is no source. */
    ta_tinyscript_bytes name;
} ta_tinyscript_diagnostic;

typedef struct { ta_tinyscript_bytes name; ta_tinyscript_bytes text; } ta_tinyscript_source;

/* Name is a canonical relative path, borrowed for this call. On success,
 * the returned source bytes must stay valid until compilation returns. */
typedef ta_tinyscript_status (*ta_tinyscript_resolve_source)(void *context,
    ta_tinyscript_bytes name, ta_tinyscript_bytes *source);

/* Compile a script source as a named () -> void entry point. Evaluating the
 * export instantiates its declarations in the receiving realm. The export
 * name is private to the embedder and introduces no guest binding. A
 * non-empty declare_name exports a second () -> void entry that only
 * instantiates the script's declarations (its functions made, its lexicals
 * uninitialized, its vars declared) and runs none of its statements: what a
 * realm needs again before ta_tinyscript_write_globals gives back its values. */
typedef struct {
    uint32_t source;
    ta_tinyscript_bytes export_name;
    ta_tinyscript_bytes declare_name; /* Empty: none. */
} ta_tinyscript_script;

/* A compile-time prediction of own named field positions. An empty function
 * name denotes a realm binding, otherwise binding names a parameter of the
 * source's top-level function. All strings are UTF-8 and borrowed for compile.
 * The generated code checks every prediction on the actual receiver. */
typedef struct {
    uint32_t source;
    ta_tinyscript_bytes function_name;
    ta_tinyscript_bytes binding;
    const ta_tinyscript_bytes *fields;
    uint32_t field_count;
} ta_tinyscript_record_layout;

/* A variable of the embedder's session, such as an SCXML chart's data: every source, module or
 * script entry, reads and writes a free identifier of this name in realm slot `slot`, before the
 * global environment, so it costs the slot alone. A script's var of the name declares nothing; any
 * other declaration of it is a compile error. A write to a read-only one throws TypeError. It is
 * not a property of globalThis. Realms of the image need slot_count above every slot named. The image
 * records them, so code the session compiles at run time binds them too. */
typedef struct {
    ta_tinyscript_bytes name; /* UTF-8, borrowed for compile. */
    uint32_t slot;
    uint32_t read_only; /* Nonzero: a write throws TypeError. */
} ta_tinyscript_session_variable;

typedef enum {
    /* Register bytecode (tinyscript.bc) for the native VM. A function with register code has a stub
     * WebAssembly body (unreachable), so only this runtime runs the image; the others' bodies are
     * WebAssembly. */
    TA_TINYSCRIPT_TARGET_DEFAULT = 0,
    TA_TINYSCRIPT_TARGET_BYTECODE = 1, /* As TA_TINYSCRIPT_TARGET_DEFAULT. */
    TA_TINYSCRIPT_TARGET_WASM = 2,     /* Clean WebAssembly only (omits tinyscript.bc). */
    /* WebAssembly for an external engine linked with tinyscript-runtime.wasm (docs/wasm-host.md): the
     * module imports its memory, its exception tag and the intrinsics from the runtime's instance. */
    TA_TINYSCRIPT_TARGET_WASM_HOST = 3,
} ta_tinyscript_target;

typedef struct {
    const ta_tinyscript_source *sources;
    uint32_t source_count;
    uint32_t entry_source;
    uint32_t debug;
    ta_tinyscript_buffer workspace; /* Scratch. Contents discarded on return. */
    ta_tinyscript_resolve_source resolve; /* Optional. Called for missing named imports. */
    void *resolve_context;
    /* Files an import may read by name that are not program sources until one is imported: modules,
     * package.json files. Borrowed for compile. Without resolve, a name neither here nor among the
     * sources is a missing file (a closed world). */
    const ta_tinyscript_source *files;
    uint32_t file_count;
    const ta_tinyscript_script *scripts;
    uint32_t script_count;
    const ta_tinyscript_record_layout *layouts;
    uint32_t layout_count;
    const ta_tinyscript_session_variable *session_variables; /* Distinct names. */
    uint32_t session_variable_count;
    uint32_t target; /* ta_tinyscript_target: 0 and 1 = bytecode, 2 = wasm only, 3 = wasm host. */
} ta_tinyscript_compile_request;

typedef struct {
    ta_tinyscript_buffer image;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_compile_result;

/* Convert UTF-8 to/from little-endian UTF-16 bytes. Lengths count bytes.
 * Malformed UTF-8 is invalid. Encoding replaces each unpaired surrogate
 * with U+FFFD. Input and output must use disjoint storage. On success
 * output->length is the byte count; failure leaves the length intact. */
ta_tinyscript_status ta_tinyscript_decode_utf8(ta_tinyscript_bytes text, ta_tinyscript_buffer *output);
ta_tinyscript_status ta_tinyscript_encode_utf8(ta_tinyscript_bytes units, ta_tinyscript_buffer *output);

typedef struct ta_tinyscript_module ta_tinyscript_module;
typedef struct ta_tinyscript_invocation ta_tinyscript_invocation;
typedef struct ta_tinyscript_executor ta_tinyscript_executor;

/* An allocator the host lends an executor for its realms' heaps: tinyactors-core's ta_allocator,
 * field for field. allocate returns size bytes aligned to align (a power of two, at most 8), or
 * NULL to refuse; release takes a block back with the size it was allocated with. */
typedef struct {
    void *context;
    void *(*allocate)(void *context, size_t size, size_t align);
    void (*release)(void *context, void *pointer, size_t size);
} ta_tinyscript_allocator;

/* A block of memory SharedArrayBuffers in many realms, on many host threads, view at once: the
 * host's. data holds max_length bytes, zero when the block is made, 8-aligned, at an address that
 * stays until the host frees the block after its last reference is released. length is the current
 * byte length: once the block is shared the engine reads it, and grow() raises it, only with
 * sequentially consistent atomic operations, and so must the host. id is the host's name for the
 * block in frames (host protocol v2's shared type). growable: made with maxByteLength. */
typedef struct {
    uint8_t *data;
    size_t max_length;
    size_t length;
    uint64_t id;
    uint32_t growable;
} ta_tinyscript_shared_block;

/* What new SharedArrayBuffer(length[, {maxByteLength}]) asks for; max_length is length when it is
 * not growable. */
typedef struct { size_t length, max_length; uint32_t growable; } ta_tinyscript_shared_request;

/* The shared memory the host lends an executor. The callbacks run on the calling realm's thread,
 * may run on several threads at once, and must not call the engine. */
typedef struct {
    void *context;
    /* A new block holding one reference for the engine, or NULL: the guest gets a RangeError. */
    ta_tinyscript_shared_block *(*create)(void *context, const ta_tinyscript_shared_request *request);
    /* The block id names in a value the host gives a realm: one more reference, or NULL (the value
     * is refused as INVALID). */
    ta_tinyscript_shared_block *(*open)(void *context, uint64_t id);
    /* One reference the engine took back: its SharedArrayBuffer was collected, or its realm closed,
     * or the value that opened it was refused. Called from inside a collection. */
    void (*release)(void *context, ta_tinyscript_shared_block *block);
} ta_tinyscript_shared_memory;

typedef struct {
    ta_tinyscript_buffer workspace;    /* The executor's own storage; retained. */
    ta_tinyscript_allocator allocator; /* Optional: the heaps of realms opened without a workspace. */
    /* Optional: SharedArrayBuffer's memory. Without create, new SharedArrayBuffer is UNSUPPORTED,
     * and a value naming a block is INVALID. */
    ta_tinyscript_shared_memory shared;
    /* The most bytes of compiled code the executor keeps for the tinyscript:compiler import, from
     * its allocator: entries no session can reach are evicted, least recently used first. Zero, or
     * no allocator: compiling at run time is unsupported. */
    size_t compile_cache_bytes;
    /* The deepest guest call a session may make: past it, the call throws a RangeError ("Maximum
     * call stack size exceeded"). Zero: 10,000. The first calls run in the executor's own storage
     * (about 90 KB of the workspace: 64 calls, or fewer with many locals); deeper ones take about
     * 300 bytes per call (more with many locals) from the rest of the workspace first, then from
     * the allocator, kept until the executor closes. Without an allocator, calls stop with that
     * RangeError where the workspace ends: a 512 KiB workspace holds about 1,400 calls of a small
     * function. */
    uint32_t max_call_depth;
} ta_tinyscript_executor_request;

/* The stacks and caches sessions run on: the value stack, the frames and the run loop's caches,
 * about 90 KB. Open one per host thread and give it to every realm that thread runs; a realm
 * borrows it while a call on it runs, and parks its live frames in its own heap when another
 * realm takes it. The executor retains its workspace, which must outlive every realm on it. */
ta_tinyscript_status ta_tinyscript_open_executor(const ta_tinyscript_executor_request *request,
                                                 ta_tinyscript_executor **executor);

/* Close an executor once its realms are closed: the code it compiled at run time goes back to its
 * allocator. Its workspace is the caller's again; the executor is no longer usable. While a realm
 * on it is open, parked or not, closing is INVALID and changes nothing. */
ta_tinyscript_status ta_tinyscript_close_executor(ta_tinyscript_executor *executor);

typedef struct {
    ta_tinyscript_bytes image;     /* Borrowed by the prepared module. */
    ta_tinyscript_buffer workspace; /* Retained by the prepared module. It also holds the intrinsics
                                     * every realm of the module shares, built here: about 37 KB kept,
                                     * about 80 KB while they are built. Too small for the
                                     * image: TA_TINYSCRIPT_LIMIT with a diagnostic; retry with
                                     * a larger one. */
} ta_tinyscript_prepare_request;

typedef struct {
    ta_tinyscript_module *module;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_prepare_result;

typedef enum {
    TA_TINYSCRIPT_UNDEFINED_VALUE, TA_TINYSCRIPT_NUMBER_VALUE, TA_TINYSCRIPT_BOOLEAN_VALUE,
    TA_TINYSCRIPT_NULL_VALUE, TA_TINYSCRIPT_STRING_VALUE,
    TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE, TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE,
    TA_TINYSCRIPT_I64_VALUE /* Raw WASM lane, eight little-endian bytes. */
} ta_tinyscript_value_kind;

typedef struct {
    ta_tinyscript_value_kind kind;
    double number; /* Number or boolean (0 or 1). */
    ta_tinyscript_bytes bytes; /* UTF-16LE or minimal big-endian CBOR bignum magnitude. */
} ta_tinyscript_value;

typedef struct {
    ta_tinyscript_bytes name;
    const double *arguments;
    uint32_t argument_count;
    /* Exclusive to this invocation; or no data, with an executor that has an allocator: its heap
     * grows from the allocator as a realm's does, capped at capacity when it is nonzero. */
    ta_tinyscript_buffer workspace;
    ta_tinyscript_bytes input; /* UTF-8 bytes for args[0], borrowed until completion. */
    const ta_tinyscript_bytes *cli_arguments; /* Borrowed array and bytes, until completion. */
    uint32_t cli_argument_count;
    const ta_tinyscript_value *values; /* invoke_values only: argument_count values. */
    /* Optional: an executor from ta_tinyscript_open_executor the invocation runs on, with its
     * allocator and compile cache; close it as a realm before the executor. NULL: an executor in
     * the workspace, which compiles nothing at run time. */
    ta_tinyscript_executor *executor;
    /* The host protocol version, as ta_tinyscript_realm_request.host_protocol says. */
    uint32_t host_protocol;
} ta_tinyscript_invoke_request;

typedef struct {
    uint32_t has_result;
    double number; /* Scalar result or yield. Use read_result for a managed result. */
    /* The CBOR effect message: borrowed until the session's reply or the next call into its
     * executor, ta_tinyscript_collect included. After TA_TINYSCRIPT_UNSUPPORTED it is the
     * reason, UTF-8 text borrowed the same way (the planned feature a program used), and
     * empty when the runtime has none. */
    ta_tinyscript_bytes message;
    uint64_t instructions;
    uint64_t request;
} ta_tinyscript_outcome;

typedef struct ta_tinyscript_compiler ta_tinyscript_compiler;

/* The compiler retains its workspace. Use separate scratch for compile_with,
 * and serialize calls to a compiler. Already emitted images are independent. */
ta_tinyscript_status ta_tinyscript_compiler_init(ta_tinyscript_buffer workspace,
                                                ta_tinyscript_compiler **compiler);
typedef enum { TA_TINYSCRIPT_PROGRAM_SYNTAX, TA_TINYSCRIPT_EXPRESSION_SYNTAX } ta_tinyscript_syntax_goal;
typedef struct {
    const ta_tinyscript_source *source; /* Borrowed for the call. */
    ta_tinyscript_syntax_goal goal;
} ta_tinyscript_syntax_request;

/* Check a whole program or one expression against the generated grammar.
 * Uses the source extension to choose JS or TS. Reports an original byte
 * offset. Binding rules and executable-profile checks belong to compilation. */
ta_tinyscript_status ta_tinyscript_check_syntax(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_syntax_request *request,
                                                ta_tinyscript_diagnostic *diagnostic);
ta_tinyscript_status ta_tinyscript_compile_with(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_request *request,
                                                ta_tinyscript_compile_result *result);
ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result);
/* A compile that asks the host for the files its imports read (d-compile-rounds), through host
 * protocol version 2: it discovers them round by round, each round's requests
 * [1, id, "source.read", [name]] answered by [2, id, bytes] or [3, id, {"name": "NotFoundError"}],
 * then compiles the request as ta_tinyscript_compile does over the request's files and the answers.
 * The request (without resolve) and the workspace, discovery's own (the answers' table, each
 * file's imports, its parser when no compiler is given), are borrowed until compile_close; so is
 * every reply frame, whose bytes the compile reads in place. */
typedef struct ta_tinyscript_compilation ta_tinyscript_compilation;
typedef struct {
    const ta_tinyscript_compile_request *request;
    ta_tinyscript_buffer workspace;
} ta_tinyscript_compile_start;
/* compiler: NULL, or one the compilation holds until compile_close. */
ta_tinyscript_status ta_tinyscript_compile_begin(ta_tinyscript_compiler *compiler,
                                                const ta_tinyscript_compile_start *start,
                                                ta_tinyscript_compilation **compilation);
/* Go on: NOTIFY with each request (outcome->request its id, outcome->message the frame, borrowed
 * until the next call); WAITING while a request of the round has no answer; DONE with the image in
 * result; INVALID, LIMIT or UNSUPPORTED with result's diagnostic, as a compile fails. */
ta_tinyscript_status ta_tinyscript_compile_run(ta_tinyscript_compilation *compilation,
                                              ta_tinyscript_compile_result *result,
                                              ta_tinyscript_outcome *outcome);
/* An answer to a request in flight. INVALID, with nothing taken, while paused on NOTIFY (run first),
 * for an id not in flight, or for a frame that is no reply. */
ta_tinyscript_status ta_tinyscript_compile_reply(ta_tinyscript_compilation *compilation,
                                                ta_tinyscript_bytes frame);
void ta_tinyscript_compile_close(ta_tinyscript_compilation *compilation);
ta_tinyscript_status ta_tinyscript_prepare(const ta_tinyscript_prepare_request *request,
                                          ta_tinyscript_prepare_result *result);
/* A module compiled with TA_TINYSCRIPT_TARGET_WASM_HOST, as the runtime prepares it: with its own
 * memory, literals and exception tag in place of the ones it imports (docs/wasm-host.md). The
 * scratch holds one section at a time; image receives the result. INVALID for bytes that are not
 * such a module; LIMIT when image or scratch is too small (retry with larger ones). */
typedef struct {
    ta_tinyscript_bytes module; /* Borrowed for the call. */
    ta_tinyscript_buffer scratch;
} ta_tinyscript_runtime_image_request;
ta_tinyscript_status ta_tinyscript_runtime_image(const ta_tinyscript_runtime_image_request *request,
                                                ta_tinyscript_buffer *image);
/* One WebAssembly module from a TA_TINYSCRIPT_TARGET_WASM_HOST module and tinyscript-runtime.wasm:
 * the runtime's functions that nothing reaches are left out, the module's imports of intrinsics call
 * the runtime's functions directly, and the module's bytes go in custom section tinyscript.module
 * for the runtime to prepare. merged receives it; scratch holds the work (about the runtime's size). */
typedef struct {
    ta_tinyscript_bytes runtime; /* tinyscript-runtime.wasm, borrowed for the call. */
    ta_tinyscript_bytes module; /* Borrowed for the call. */
    ta_tinyscript_buffer scratch;
} ta_tinyscript_merge_request;
ta_tinyscript_status ta_tinyscript_merge(const ta_tinyscript_merge_request *request, ta_tinyscript_buffer *merged);
/* Evaluate the entry module, then call request.name if it is exported.
 * An empty name evaluates the module alone. The optional export must have
 * zero parameters. Drive effects and fuel with the ordinary run/reply API. */
ta_tinyscript_status ta_tinyscript_start_program(const ta_tinyscript_module *module,
                                                const ta_tinyscript_invoke_request *request,
                                                ta_tinyscript_invocation **invocation);
ta_tinyscript_status ta_tinyscript_invoke(const ta_tinyscript_module *module,
                                         const ta_tinyscript_invoke_request *request,
                                         ta_tinyscript_invocation **invocation);
/* Pass request.argument_count values in request.values and leave
 * request.arguments NULL; invoke and start_program take no values. Values are
 * copied before this call returns. Other borrowed request fields retain their
 * documented lifetimes. */
ta_tinyscript_status ta_tinyscript_invoke_values(const ta_tinyscript_module *module,
                                                const ta_tinyscript_invoke_request *request,
                                                ta_tinyscript_invocation **invocation);
/* A realm runs one export at a time. Its prepared image and exclusive
 * workspace outlive every call. A realm opened with no workspace data, on an executor with an
 * allocator, takes its heap from the allocator instead: opened small, grown and shrunk as its live
 * size changes. A workspace.capacity of 0 sets no cap; any other is the embedder's cap: the realm
 * never holds more than that many bytes in all, a collection's move included (TA_TINYSCRIPT_LIMIT
 * beyond). Slots
 * initially hold JavaScript undefined.
 * Saved guest objects retain identity across calls and explicit collection. */
/* A time zone's rules, made by the host from tzdata: from each transition's instant (milliseconds
 * since the epoch, UTC) on, the offset (milliseconds local time is ahead of UTC) holds; before the
 * first, initial_offset. Instants ascend. A local time in a gap or an overlap takes the offset
 * before the transition. Tinyscript keeps no time-zone database or names. */
typedef struct { int64_t instant; int32_t offset; } ta_tinyscript_zone_transition;
typedef struct {
    const ta_tinyscript_zone_transition *transitions;
    uint32_t count;
    int32_t initial_offset;
} ta_tinyscript_time_zone;
typedef struct {
    const ta_tinyscript_module *module;
    ta_tinyscript_buffer workspace; /* Exclusive to the realm; or no data and a cap (0: none). */
    uint32_t slot_count;
    ta_tinyscript_executor *executor; /* Borrowed; outlives the realm. */
    /* Date's local time, borrowed with its transitions for the realm's life; NULL: UTC. */
    const ta_tinyscript_time_zone *time_zone;
    /* The host protocol version the realm speaks, built-in effects included: 0 or 1 is version 1;
     * 2 is version 2 (spec/host-protocol-v2.xml), up to ta_tinyscript_host_protocol_version(). Any
     * other value is INVALID. */
    uint32_t host_protocol;
} ta_tinyscript_realm_request;
/* The newest host protocol version the engine speaks (2); a realm asks for one in
 * ta_tinyscript_realm_request.host_protocol. */
uint32_t ta_tinyscript_host_protocol_version(void);
ta_tinyscript_status ta_tinyscript_open_realm(const ta_tinyscript_realm_request *request,
                                              ta_tinyscript_invocation **realm);
/* Release a realm from its executor, and its heap to the allocator, before its workspace is freed
 * or reused. The realm is no longer usable; its executor's other realms are unaffected. */
ta_tinyscript_status ta_tinyscript_close_realm(ta_tinyscript_invocation *realm);
/* Between calls, copy a primitive into a slot. NULL releases the previous
 * value and sets the slot to undefined. */
ta_tinyscript_status ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot,
                                              const ta_tinyscript_value *value);
/* Install or update a host-owned, non-enumerable global between calls.
 * The name slot holds a string. The value is copied by identity and stays
 * rooted when its input slot is reused. Existing guest properties and
 * standard global constants cannot be replaced by this operation. */
ta_tinyscript_status ta_tinyscript_bind_global(ta_tinyscript_invocation *realm, uint32_t name_slot, uint32_t value_slot);
/* Exchange one definite-length CBOR data value between calls. Records use
 * text keys. Arrays, UTF-8 strings, Numbers, tagged BigInts, booleans, null
 * and undefined retain their JavaScript types. A rejected import preserves
 * both the slot and the preceding call result. Scratch and message/output
 * are exclusive caller-owned buffers disjoint from the realm and each other.
 * On a short output or scratch buffer, retry with more space. */
typedef struct {
    uint32_t slot;
    ta_tinyscript_bytes message;
    ta_tinyscript_buffer scratch;
} ta_tinyscript_cbor_write;
typedef struct {
    uint32_t slot;
    ta_tinyscript_buffer scratch;
} ta_tinyscript_cbor_read;
ta_tinyscript_status ta_tinyscript_write_cbor_slot(ta_tinyscript_invocation *realm,
                                                  const ta_tinyscript_cbor_write *request);
ta_tinyscript_status ta_tinyscript_read_cbor_slot(ta_tinyscript_invocation *realm,
                                                 const ta_tinyscript_cbor_read *request,
                                                 ta_tinyscript_buffer *output);
ta_tinyscript_status ta_tinyscript_save_result(ta_tinyscript_invocation *realm, uint32_t slot);
/* Between calls, a session's global state as values: a CBOR map {"g": {name: value} the global
 * object's own data properties the image's global lacks, enumerable, writable and configurable (or
 * declared by the script), "l": {name: [kind] or [kind, value]} the script environment's lexical
 * bindings, kind "let" or "const", the value absent while uninitialized, "a": {name: [attributes,
 * value]} every other own data property that differs from the image's global, a built-in the
 * session overwrote or a property it defined, attributes 1 enumerable | 2 writable | 4
 * configurable, "d": [name] the image global's properties the session deleted}, "a" and "d" only
 * when not empty, each value written as ta_tinyscript_read_cbor_slot writes one; write_globals takes
 * the same map. Built-ins as the image has them and host-owned globals are not state, nor a global
 * a script's function declaration made while it holds a function: the
 * script's declare entry makes it again (if the guest gave the name another function, the declared
 * one comes back). Any other value outside the value table answers UNSUPPORTED, with the binding's
 * UTF-8 name in refused when it fits (its length the name's either way). A short output or scratch
 * answers LIMIT: retry with more space. */
typedef struct {
    ta_tinyscript_buffer scratch;
    ta_tinyscript_buffer *refused; /* NULL: the name is not wanted. */
} ta_tinyscript_globals_read;
ta_tinyscript_status ta_tinyscript_read_globals(ta_tinyscript_invocation *realm,
                                               const ta_tinyscript_globals_read *request,
                                               ta_tinyscript_buffer *output);
/* That map back, between calls, into a realm whose scripts' declare entries ran: each "g" pair a
 * data property of the global object (refused over a built-in or a host-owned global), each "l"
 * pair's value into the uninitialized lexical binding of that name and kind, which must exist.
 * INVALID refuses a message that does not fit; the realm may then hold some of its bindings. */
typedef struct {
    ta_tinyscript_bytes message;
    ta_tinyscript_buffer scratch;
} ta_tinyscript_globals_write;
ta_tinyscript_status ta_tinyscript_write_globals(ta_tinyscript_invocation *realm,
                                                const ta_tinyscript_globals_write *request);
typedef struct {
    ta_tinyscript_bytes name;
    const uint32_t *slots;
    uint32_t argument_count;
} ta_tinyscript_call_request;
/* Call by slot index, then drive run/reply/resume normally. A rejected
 * call preserves the preceding result, but a run its fuel stopped is
 * abandoned first (ta_tinyscript_run). Job boundaries are explicit. */
ta_tinyscript_status ta_tinyscript_call(ta_tinyscript_invocation *realm, const ta_tinyscript_call_request *request);
/* Run the promise jobs a call left queued. Each call drains its jobs at its end, as HTML's microtask
 * checkpoint after a script does, but a drain starts a job only while an eighth of the run's fuel is
 * left, so a run that would run out ends between jobs and keeps the rest queued, in order. Call this
 * between calls, at the embedder's next stable point and before the realm's next event: OK starts
 * the jobs as a call of their own, which ta_tinyscript_run drives like any call (with its own fuel;
 * DONE once the jobs it started are done, maybe with more left: call again). That DONE keeps the
 * preceding call's result, if it had one, so read_result and read_settled read it again (an async
 * main's promise, settled by a timer whose reply queued the jobs). DONE
 * means no job is queued: nothing ran, and the preceding result stays. A run stopped on its fuel is
 * abandoned first (ta_tinyscript_run); INVALID refuses it while a call is suspended or waits on an
 * effect. LIMIT: the driver could not start, and the jobs stay queued. */
ta_tinyscript_status ta_tinyscript_run_jobs(ta_tinyscript_invocation *realm);
/* Read a DONE result or an uncaught THROWN payload. For byte-valued results, storage.length reports the
 * required size on LIMIT. Retry with a larger buffer without rerunning. */
ta_tinyscript_status ta_tinyscript_read_result(const ta_tinyscript_invocation *invocation,
                                              ta_tinyscript_buffer *storage,
                                              ta_tinyscript_value *value);
/* A DONE call's result as the value table's CBOR, written to output as ta_tinyscript_read_cbor_slot
 * writes a slot's value: records with text keys and dense arrays, through scratch; NaN, the
 * infinities and -0 as floats, BigInts as tags 2 and 3, undefined as simple value 23. A promise
 * result that is fulfilled (an async function's, once its jobs ran) gives its value. UNSUPPORTED:
 * a value outside the table (a function, a symbol, a pending or rejected promise, a cycle) or a raw
 * i64 result.
 * INVALID: no DONE result. LIMIT: output or scratch is short; retry with more without rerunning. */
ta_tinyscript_status ta_tinyscript_read_result_cbor(ta_tinyscript_invocation *invocation, ta_tinyscript_buffer scratch,
                                                   ta_tinyscript_buffer *output);
/* An uncaught exception (TA_TINYSCRIPT_THROWN). name and message are the thrown object's, string
 * values found on it or its prototypes, as UTF-16LE in storage; empty for a thrown primitive or a
 * missing or non-string property. file, line and column say where it was first thrown: the source
 * name borrowed from the image, the one-based line and byte column of the call or throw there,
 * empty and 0 when unknown (an image without tinyscript.positions, another session ran since). */
typedef struct {
    ta_tinyscript_bytes name;
    ta_tinyscript_bytes message;
    ta_tinyscript_bytes file;
    uint32_t line, column;
} ta_tinyscript_exception;
/* Read the uncaught exception of a THROWN invocation. storage.length reports the size name and
 * message need on LIMIT; retry with a larger buffer without rerunning. */
ta_tinyscript_status ta_tinyscript_read_exception(const ta_tinyscript_invocation *invocation,
                                                 ta_tinyscript_buffer *storage,
                                                 ta_tinyscript_exception *exception);
/* The settlement of the promise a DONE call returned (an async function's, say), read once the call's
 * jobs ran: each call drains its jobs at its end, and ta_tinyscript_run_jobs runs any it left. state
 * is pending, fulfilled or rejected. A fulfilled value, and a rejection's reason, is value as
 * ta_tinyscript_read_result reads a result; a rejection's reason also has name and message, the
 * strings ta_tinyscript_read_exception gives a thrown object (empty for a primitive), as UTF-16LE
 * in storage before value's bytes. INVALID: no DONE result, or a result that is no promise.
 * UNSUPPORTED: the value is an object or a symbol (state, and a reason's name and message, are
 * set). LIMIT: storage.length reports the size needed; retry with a larger buffer without rerunning. */
typedef enum {
    TA_TINYSCRIPT_PROMISE_PENDING, TA_TINYSCRIPT_PROMISE_FULFILLED, TA_TINYSCRIPT_PROMISE_REJECTED
} ta_tinyscript_promise_state;
typedef struct {
    uint32_t state; /* ta_tinyscript_promise_state */
    ta_tinyscript_value value;
    ta_tinyscript_bytes reason_name, reason_message;
} ta_tinyscript_settled;
ta_tinyscript_status ta_tinyscript_read_settled(const ta_tinyscript_invocation *invocation,
                                               ta_tinyscript_buffer *storage,
                                               ta_tinyscript_settled *settled);
typedef struct {
    size_t before_bytes, after_bytes; /* Payload plus handle slots. */
    uint32_t live_handles;
} ta_tinyscript_collection;

/* Collect between execution slices, including while parked on an effect or
 * yield. Use separate exclusive scratch for this call. LIMIT leaves the
 * invocation intact. A parked request stays parked, but its message is not kept: read or copy
 * outcome.message before collecting; the next run gives it back empty. Under host protocol version
 * 1 a message in the packet buffer stays valid until the reply. */
ta_tinyscript_status ta_tinyscript_collect(ta_tinyscript_invocation *invocation,
                                          ta_tinyscript_buffer scratch,
                                          ta_tinyscript_collection *result);
/* End the current JavaScript job after a generator yields or the entry
 * returns or throws. Releases WeakRef keep-alives. Collection is separate.
 * A fuel pause or a pending synchronous host call is still inside the job. */
ta_tinyscript_status ta_tinyscript_end_job(ta_tinyscript_invocation *invocation);
/* Run the call for at most fuel instructions. YIELD means the fuel ran out: run again to continue
 * where it stopped, or abandon the stopped run with a new call, or with any other call that needs
 * the realm between calls (write_slot, bind_global, write_cbor_slot, read_cbor_slot, read_globals,
 * write_globals). An abandoned run is unwound as an uncaught exception would be, but no guest code
 * runs: no finally block, no iterator's return; a native it paused is dropped, and a generator whose
 * body was running reads as completed. Writes the stopped run made to the heap stay, as with a
 * script that threw. A stopped module start leaves the start failed (TRAP). */
ta_tinyscript_status ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                      ta_tinyscript_outcome *outcome);
typedef enum {
    TA_TINYSCRIPT_NEXT,
    TA_TINYSCRIPT_RETURN,
    TA_TINYSCRIPT_THROW,
} ta_tinyscript_resume_kind;

/* The completion a SUSPENDED run resumes with: kind (ta_tinyscript_resume_kind), the request of the
 * outcome it suspended with, and the value: value, or with value NULL the value table's CBOR in
 * cbor (read through scratch), or with neither undefined. NEXT is the value the yield gives. RETURN
 * and THROW act where the yield is when a try guards it (its finally blocks run, a catch takes the
 * throw); otherwise they end the call as DONE with the value as its result, or THROWN with it
 * thrown. Values are copied before this call returns. */
typedef struct {
    uint32_t kind;
    uint64_t request;
    const ta_tinyscript_value *value;
    ta_tinyscript_bytes cbor;
    ta_tinyscript_buffer scratch;
} ta_tinyscript_resume_request;

ta_tinyscript_status ta_tinyscript_resume(ta_tinyscript_invocation *invocation,
                                         const ta_tinyscript_resume_request *request);
/* Unwind the call in flight, as an abandoned run is (ta_tinyscript_run): one its fuel stopped
 * (YIELD), one paused on an effect (EFFECT, NOTIFY), a module start waiting on async replies
 * (WAITING), or a suspended generator (SUSPENDED). No guest code runs: no finally block, no
 * iterator's return. Async requests already handed out stay in flight; their replies are still
 * taken. A cancelled module start leaves the start failed (TRAP). The session is then between
 * calls with no result. OK as well, changing nothing, when no call is in flight. */
ta_tinyscript_status ta_tinyscript_cancel(ta_tinyscript_invocation *invocation);
/* Configure storage for request(method, args) from "tinyscript:host".
 * The host owns both buffers exclusively until replacement or realm teardown.
 * Keep them disjoint from each other, the realm, and messages supplied to
 * reply. A parked request borrows the packet buffer until accepted. */
ta_tinyscript_status ta_tinyscript_set_host_buffers(ta_tinyscript_invocation *realm,
                                                    ta_tinyscript_buffer packet, ta_tinyscript_buffer scratch);
/* Accept a CBOR response to the pending effect. Malformed or stale replies
 * return INVALID without consuming the request. */
ta_tinyscript_status ta_tinyscript_reply(ta_tinyscript_invocation *invocation,
                                        ta_tinyscript_bytes message);
ta_tinyscript_status ta_tinyscript_disassemble(const ta_tinyscript_module *module,
                                              ta_tinyscript_buffer *output);

#endif
