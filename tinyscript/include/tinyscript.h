#ifndef TA_TINYSCRIPT_H
#define TA_TINYSCRIPT_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* The library's version, as this header gives it; ta_tinyscript_version answers the one linked. */
typedef enum {
    TA_TINYSCRIPT_VERSION_MAJOR = 0, TA_TINYSCRIPT_VERSION_MINOR = 1, TA_TINYSCRIPT_VERSION_PATCH = 0
} ta_tinyscript_header_version;
typedef struct { uint32_t major, minor, patch; } ta_tinyscript_version_number;
ta_tinyscript_version_number ta_tinyscript_version(void);
/* The host protocol the engine speaks, the version of spec/host-protocol.xml: 1. */
uint32_t ta_tinyscript_host_protocol_version(void);

typedef struct { const uint8_t *data; size_t length; } ta_tinyscript_bytes;
typedef struct { uint8_t *data; size_t capacity; size_t length; } ta_tinyscript_buffer;

typedef enum {
    TA_TINYSCRIPT_OK,
    /* The request, or the state it finds, refuses the call, and the same call refuses again. Also a
     * call on a session that cannot park the engine's current session to take the engine over. */
    TA_TINYSCRIPT_INVALID,
    TA_TINYSCRIPT_UNSUPPORTED,
    /* A buffer is short. A call that fills a caller's ta_tinyscript_buffer sets its length to the
     * bytes it needs, so one retry with that capacity succeeds; the length is 0 when an engine buffer
     * (its host scratch, a merge's or conversion's scratch) is the short one, and only a larger one of
     * those helps. */
    TA_TINYSCRIPT_LIMIT,
    TA_TINYSCRIPT_TRAP,
    TA_TINYSCRIPT_YIELD,
    TA_TINYSCRIPT_EFFECT,
    TA_TINYSCRIPT_DONE,
    TA_TINYSCRIPT_SUSPENDED,
    TA_TINYSCRIPT_THROWN,
    /* The run paused to hand out a one-way notification (step.request
     * 0) or an async request's frame (step.request its id). Read or copy step.message and run
     * again; no reply answers it. */
    TA_TINYSCRIPT_NOTIFY,
    /* A resumable compile (ta_tinyscript_compile_run) handed out every request of its round and waits
     * for answers: give them with ta_tinyscript_compile_reply, then run again. A session's module
     * start whose top-level await waits on an async request (a timer.set, a fetch) stops with it
     * too: answer one of its outstanding requests with ta_tinyscript_reply, then run again. */
    TA_TINYSCRIPT_WAITING,
    /* A session offload made by another program, another build of the runtime, another format, or
     * under another scope key: intact, but not this process's to reload. Start a new session. */
    TA_TINYSCRIPT_STALE,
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
    /* WebAssembly for an external engine linked with tinyscript-runtime.wasm (docs/wasm-host.md): the
     * module imports its memory, its exception tag and the intrinsics from the runtime's instance, and
     * carries register code (tinyscript.bc) for its suspending functions and for tinyscript run. */
    TA_TINYSCRIPT_TARGET_WASM = 2,
} ta_tinyscript_target;

typedef struct ta_tinyscript_compiler ta_tinyscript_compiler;

typedef struct {
    const ta_tinyscript_source *sources;
    uint32_t source_count;
    uint32_t entry_source;
    uint32_t debug;
    ta_tinyscript_buffer workspace; /* Scratch. Contents discarded on return. */
    /* Files an import may read by name that are not program sources until one is imported: modules,
     * package.json files. Borrowed for compile. A name neither here nor among the sources is a
     * missing file (a closed world); ta_tinyscript_compile_begin asks the host for it instead. */
    const ta_tinyscript_source *files;
    uint32_t file_count;
    const ta_tinyscript_script *scripts;
    uint32_t script_count;
    const ta_tinyscript_record_layout *layouts;
    uint32_t layout_count;
    const ta_tinyscript_session_variable *session_variables; /* Distinct names. */
    uint32_t session_variable_count;
    uint32_t target; /* ta_tinyscript_target. */
    /* Optional: a compiler from ta_tinyscript_compiler_init whose parsers the compile reuses; NULL:
     * the compile builds its own in workspace. */
    ta_tinyscript_compiler *compiler;
} ta_tinyscript_compile_request;

typedef struct {
    ta_tinyscript_buffer image;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_compile_result;

/* Convert UTF-8 to/from little-endian UTF-16 bytes. Lengths count bytes.
 * Malformed UTF-8 is invalid. Encoding replaces each unpaired surrogate
 * with U+FFFD. Input and output must use disjoint storage. On success
 * output->length is the byte count; on LIMIT, the byte count the output needs; INVALID leaves the
 * length intact. */
ta_tinyscript_status ta_tinyscript_decode_utf8(ta_tinyscript_bytes text, ta_tinyscript_buffer *output);
ta_tinyscript_status ta_tinyscript_encode_utf8(ta_tinyscript_bytes units, ta_tinyscript_buffer *output);

/* The embedding model: a compiled image opened as a Program, which Sessions on an Engine run, each
 * run handing back a Step. A program is immutable and may be shared by many engines on many threads;
 * an engine is used by one thread at a time; a session belongs to one engine and runs one call at a
 * time. A session closes before its engine and its program. */
typedef struct ta_tinyscript_program ta_tinyscript_program;
typedef struct ta_tinyscript_session ta_tinyscript_session;
typedef struct ta_tinyscript_engine ta_tinyscript_engine;

/* An allocator the host lends an engine or a program: tinyactors-core's ta_allocator,
 * field for field. allocate returns size bytes aligned to align (a power of two, at most 8), or
 * NULL to refuse; release takes a block back with the size it was allocated with. */
typedef struct {
    void *context;
    void *(*allocate)(void *context, size_t size, size_t align);
    void (*release)(void *context, void *pointer, size_t size);
} ta_tinyscript_allocator;

/* A block of memory SharedArrayBuffers in many sessions, on many host threads, view at once: the
 * host's. data holds max_length bytes, zero when the block is made, 8-aligned, at an address that
 * stays until the host frees the block after its last reference is released. length is the current
 * byte length: once the block is shared the engine reads it, and grow() raises it, only with
 * sequentially consistent atomic operations, and so must the host. id is the host's name for the
 * block in frames (the host protocol's shared type). growable: made with maxByteLength. */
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

/* The shared memory the host lends an engine. The callbacks run on the calling session's thread,
 * may run on several threads at once, and must not call the engine. */
typedef struct {
    void *context;
    /* A new block holding one reference for the engine, or NULL: the guest gets a RangeError. */
    ta_tinyscript_shared_block *(*create)(void *context, const ta_tinyscript_shared_request *request);
    /* The block id names in a value the host gives a session: one more reference, or NULL (the
     * value is refused as INVALID). */
    ta_tinyscript_shared_block *(*open)(void *context, uint64_t id);
    /* One reference the engine took back: its SharedArrayBuffer was collected, or its session
     * closed, or the value that opened it was refused. Called from inside a collection. */
    void (*release)(void *context, ta_tinyscript_shared_block *block);
} ta_tinyscript_shared_memory;

/* The ECMA-262 host hooks an engine reports through the host protocol, bits of the engine
 * request's host_hooks. PROMISE_REJECTION (HostPromiseRejectionTracker): at the end of each
 * microtask turn one notification [4, "promise.rejection", [[[id, "reject", reason] or
 * [id, "handle"], ...]]] lists the rejections the turn left unhandled and those a later turn
 * handled; a rejection handled in its own turn sends nothing. COMPILE_STRINGS
 * (HostEnsureCanCompileStrings): a compile of a string at run time (eval, Function and its kin,
 * ShadowRealm's evaluate, tinyscript:compiler) first asks [0, id, "compiler.allow", [kind, params,
 * body, realm]]; the reply true allows it once, "cache" allows the same code in the same realm for
 * the rest of the session, and false or a thrown reply makes the call throw an EvalError. */
typedef enum { TA_TINYSCRIPT_HOOK_PROMISE_REJECTION = 1, TA_TINYSCRIPT_HOOK_COMPILE_STRINGS = 2 } ta_tinyscript_host_hook;

typedef struct {
    ta_tinyscript_buffer workspace;    /* The engine's own storage; retained. */
    ta_tinyscript_allocator allocator; /* Optional: heaps of sessions opened without a workspace. */
    /* Optional: SharedArrayBuffer's memory. Without create, new SharedArrayBuffer is UNSUPPORTED,
     * and a value naming a block is INVALID. */
    ta_tinyscript_shared_memory shared;
    /* The most bytes of compiled code the engine keeps for the tinyscript:compiler import, from
     * its allocator: entries no session can reach are evicted, least recently used first. Zero, or
     * no allocator: compiling at run time is unsupported. */
    size_t compile_cache_bytes;
    /* The deepest guest call a session may make: past it, the call throws a RangeError ("Maximum
     * call stack size exceeded"). Zero: 10,000. The first calls run in the engine's own storage
     * (about 148 KiB of the workspace: 64 calls, or fewer with many locals); deeper ones take about
     * 300 bytes per call (more with many locals) from the rest of the workspace first, then from
     * the allocator, kept until the engine closes. Without an allocator, calls stop with that
     * RangeError where the workspace ends: a 512 KiB workspace holds about 1,400 calls of a small
     * function. */
    uint32_t max_call_depth;
    /* Where request(method, args) from "tinyscript:host" writes its frame (a step's message), for
     * every session on the engine: data, the host's, retained and disjoint from every workspace;
     * or no data and a capacity, a block of that size from the allocator, kept until the engine
     * closes. Capacity 0: no packet, so such a request fails with LIMIT, and Intl uses only the
     * locale data it carries. A larger frame fails with LIMIT. */
    ta_tinyscript_buffer host_packet;
    /* Where CBOR the engine reads or writes is laid out (a reply's value, a slot's, a global's, a
     * result's, a request's arguments), as host_packet is given: data, the host's, retained; or no
     * data and a capacity, a block from the allocator, kept until the engine closes. Capacity 0:
     * none, and those calls answer LIMIT. It bounds a value's nesting and size, not the heap's. */
    ta_tinyscript_buffer host_scratch;
    /* The host hooks reported (ta_tinyscript_host_hook bits). 0: ECMA-262's defaults, no report and
     * every compile allowed. Any other bit, or a hook without a host packet and a host scratch, is
     * INVALID. */
    uint32_t host_hooks;
} ta_tinyscript_engine_request;

/* The stacks and caches sessions run on: the value stack, the frames and the run loop's caches,
 * at least about 148 KiB of workspace (256 KiB recommended), and the host packet and scratch. Open
 * one per host thread and give it to every session that thread runs; a session borrows it while a
 * call on it runs, and parks its live frames in its own heap when another session takes it (a call
 * whose session cannot park the current one answers INVALID). The engine retains its workspace and
 * buffers, which must outlive every session on it. */
ta_tinyscript_status ta_tinyscript_engine_open(const ta_tinyscript_engine_request *request,
                                               ta_tinyscript_engine **engine);

/* Close an engine once its sessions are closed: the code it compiled at run time, its stacks and
 * its buffers go back to its allocator. Its workspace is the caller's again; the engine is no longer
 * usable. While a session on it is open, parked or not, closing is INVALID and changes nothing. */
ta_tinyscript_status ta_tinyscript_engine_close(ta_tinyscript_engine *engine);

typedef struct {
    /* Borrowed until the program closes. For merged WebAssembly runtime preparation, pass only
     * the tinyscript.metadata payload; for inspection, pass the full merged binary. */
    ta_tinyscript_bytes image;
    /* The program's storage, retained, which also holds the intrinsics every session of the
     * program shares, built here: about 37 KB kept, about 80 KB while they are built. Too small for
     * the image: LIMIT with a diagnostic; retry with a larger one. No data: a block from allocator,
     * sized from the image (and up to sixteen times that when its tables need more), which
     * program_close gives back. */
    ta_tinyscript_buffer workspace;
    ta_tinyscript_allocator allocator;
    /* Zero: engine WebAssembly images open as metadata only; a merged module's tinyscript.metadata
     * payload contains declarations and locals, no instructions. Nonzero: validate and decode
     * WebAssembly bodies for disassembly. A full merged binary uses tinyscript.relocations to map
     * its actual relocated guest bodies to guest function indices. Native image loading is unchanged. */
    uint32_t inspection;
} ta_tinyscript_program_request;

/* Open a compiled image or a merged module's tinyscript.metadata payload as a program: its metadata
 * validated and its intrinsics built; native code is always validated and decoded, engine
 * WebAssembly bodies only with inspection. Inspect a merged module from its full binary, not its
 * instruction-free metadata payload. A program is immutable: sessions on any engine, on any thread,
 * may run it at once. diagnostic (optional)
 * says why an image is refused. */
ta_tinyscript_status ta_tinyscript_program_open(const ta_tinyscript_program_request *request,
                                                ta_tinyscript_program **program,
                                                ta_tinyscript_diagnostic *diagnostic);
/* Close a program once its sessions are closed: a block from the allocator goes back to it, a
 * workspace is the caller's again. */
void ta_tinyscript_program_close(ta_tinyscript_program *program);
/* The program's functions as text, one instruction a line. LIMIT: output->length is the capacity
 * the listing needs; list again into one that large. */
ta_tinyscript_status ta_tinyscript_disassemble(const ta_tinyscript_program *program,
                                              ta_tinyscript_buffer *output);

typedef enum {
    TA_TINYSCRIPT_UNDEFINED_VALUE, TA_TINYSCRIPT_NUMBER_VALUE, TA_TINYSCRIPT_BOOLEAN_VALUE,
    TA_TINYSCRIPT_NULL_VALUE, TA_TINYSCRIPT_STRING_VALUE,
    TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE, TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE
} ta_tinyscript_value_kind;

typedef struct {
    ta_tinyscript_value_kind kind;
    double number; /* Number or boolean (0 or 1). */
    ta_tinyscript_bytes bytes; /* UTF-16LE or minimal big-endian CBOR bignum magnitude. */
} ta_tinyscript_value;

/* What a run stopped at. Its views are borrowed until the next call into its engine, any session's,
 * ta_tinyscript_collect included. */
typedef struct {
    uint32_t has_result;
    double number; /* Scalar result or yield. Use read_result for a managed result. */
    /* The CBOR effect message, in the engine's host packet. After TA_TINYSCRIPT_UNSUPPORTED it is
     * the reason, UTF-8 text (the planned feature a program used), and empty when the runtime has
     * none. */
    ta_tinyscript_bytes message;
    uint64_t instructions;
    uint64_t request;
} ta_tinyscript_step;

/* The compiler retains its workspace. Use separate scratch in the compile request, and serialize
 * calls to a compiler. Already emitted images are independent. */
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
ta_tinyscript_status ta_tinyscript_compile(const ta_tinyscript_compile_request *request,
                                          ta_tinyscript_compile_result *result);
/* A compile that asks the host for the files its imports read (d-compile-rounds), through host
 * protocol: it discovers them round by round, each round's requests
 * [1, id, "source.read", [name]] answered by [2, id, bytes] or [3, id, {"name": "NotFoundError"}],
 * then compiles the request as ta_tinyscript_compile does over the request's files and the answers.
 * The request and the workspace, discovery's own (the answers' table, each
 * file's imports, its parser when the request names no compiler), are borrowed until compile_close;
 * so is every reply frame, whose bytes the compile reads in place. */
typedef struct ta_tinyscript_compilation ta_tinyscript_compilation;
typedef struct {
    const ta_tinyscript_compile_request *request;
    ta_tinyscript_buffer workspace;
} ta_tinyscript_compile_start;
ta_tinyscript_status ta_tinyscript_compile_begin(const ta_tinyscript_compile_start *start,
                                                ta_tinyscript_compilation **compilation);
/* Go on: NOTIFY with each request (step->request its id, step->message the frame, borrowed until
 * the next call); WAITING while a request of the round has no answer; DONE with the image in
 * result; INVALID, LIMIT or UNSUPPORTED with result's diagnostic, as a compile fails. */
ta_tinyscript_status ta_tinyscript_compile_run(ta_tinyscript_compilation *compilation,
                                              ta_tinyscript_compile_result *result,
                                              ta_tinyscript_step *step);
/* An answer to a request in flight. INVALID, with nothing taken, while paused on NOTIFY (run first),
 * for an id not in flight, or for a frame that is no reply. */
ta_tinyscript_status ta_tinyscript_compile_reply(ta_tinyscript_compilation *compilation,
                                                ta_tinyscript_bytes frame);
void ta_tinyscript_compile_close(ta_tinyscript_compilation *compilation);
/* A module compiled with TA_TINYSCRIPT_TARGET_WASM, as the runtime prepares it: with its own
 * memory, literals and exception tag in place of the ones it imports (docs/wasm-host.md). The
 * scratch holds one section at a time; image receives the result. INVALID for bytes that are not
 * such a module. LIMIT: image->length is the capacity the image needs (convert again into one that
 * large), or 0 when the scratch is too small (retry with a larger scratch). */
typedef struct {
    ta_tinyscript_bytes module; /* Borrowed for the call. */
    ta_tinyscript_buffer scratch;
    /* 1 for a listing: keep every function's body as the engine runs it and remove the metadata-only
     * engine marker, so preparation decodes instructions for ta_tinyscript_disassemble. Such an
     * image is listed, not run. Otherwise preparation opens engine metadata without decoding bodies. */
    uint32_t listing;
} ta_tinyscript_runtime_image_request;
ta_tinyscript_status ta_tinyscript_runtime_image(const ta_tinyscript_runtime_image_request *request,
                                                ta_tinyscript_buffer *image);
/* One WebAssembly module from a TA_TINYSCRIPT_TARGET_WASM module and tinyscript-runtime.wasm:
 * the runtime's functions that nothing reaches are left out, the module's imports of intrinsics call
 * the runtime's functions directly, and tinyscript.metadata carries guest declarations and TinyScript
 * custom metadata, not a complete embedded module. Its payload starts with {'T','S','M',0,1,0,0,0};
 * section kind 14 replaces code with an unsigned LEB128 function count and one unsigned LEB128 byte
 * length and locals declaration per defined function, including its local group count but no
 * instructions. Hosts pass that payload alone to ta_tinyscript_program_open for runtime preparation.
 * tinyscript.relocations separately maps the actual relocated guest bodies for inspection of the
 * full merged binary. merged receives the binary; scratch holds the work (about the runtime's size).
 * LIMIT: merged->length is the capacity the module needs (merge again into one that large), or 0
 * when the scratch is too small (retry with a larger scratch). */
typedef struct {
    ta_tinyscript_bytes runtime; /* tinyscript-runtime.wasm, borrowed for the call. */
    ta_tinyscript_bytes module; /* Borrowed for the call. */
    ta_tinyscript_buffer scratch;
} ta_tinyscript_merge_request;
ta_tinyscript_status ta_tinyscript_merge(const ta_tinyscript_merge_request *request, ta_tinyscript_buffer *merged);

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

/* A session: one guest realm of a program, on an engine. It runs one call at a time; its slots,
 * globals and saved objects keep their identity across calls and collections. Its workspace is
 * exclusive to it; with no data, its heap comes from the engine's allocator instead: opened small,
 * grown and shrunk as its live size changes, never more than capacity bytes in all when capacity is
 * nonzero (a collection's move included; LIMIT beyond). Slots initially hold undefined. Every
 * session speaks the host protocol of spec/host-protocol.xml, its built-in effects included. */
typedef struct {
    const ta_tinyscript_program *program; /* Borrowed; outlives the session. */
    ta_tinyscript_engine *engine;         /* Borrowed; outlives the session. */
    ta_tinyscript_buffer workspace;
    uint32_t slot_count;
    /* Date's local time, borrowed with its transitions for the session's life; NULL: UTC. */
    const ta_tinyscript_time_zone *time_zone;
    /* The program's input (args[0], UTF-8) and command-line arguments, which its first call, the
     * module start's, reads: borrowed until that call ends. */
    ta_tinyscript_bytes input;
    const ta_tinyscript_bytes *cli_arguments;
    uint32_t cli_argument_count;
} ta_tinyscript_session_request;
ta_tinyscript_status ta_tinyscript_session_open(const ta_tinyscript_session_request *request,
                                                ta_tinyscript_session **session);
/* Release a session from its engine, and its heap to the allocator, before its workspace is freed
 * or reused. The session is no longer usable; its engine's other sessions are unaffected. */
ta_tinyscript_status ta_tinyscript_session_close(ta_tinyscript_session *session);

/* Session offloading: a session written out as bytes, closed, and reloaded later into a new
 * session in the same state, on this engine or another of the same build. An offload is
 * ephemeral: it names the program and the runtime build it came from, and reloads only with them
 * and the same scope key (STALE otherwise). To keep a session's data across builds, read it out as
 * values and pass them to a new session. */
typedef enum {
    TA_TINYSCRIPT_OFFLOAD_DEFAULT = 0,
    TA_TINYSCRIPT_OFFLOAD_NO_COLLECT = 1u << 0, /* Do not collect first: dead objects go in too. */
} ta_tinyscript_offload_flags;
typedef struct {
    uint32_t flags; /* ta_tinyscript_offload_flags. */
    /* 32 bytes, borrowed for the call: the offload is authenticated with HMAC-SHA-256 under it and
     * reloads only with it. NULL: checked with SHA-256 only. */
    const uint8_t *scope_key;
} ta_tinyscript_offload_request;
/* Write a session, in any state but a trapped one (paused mid-run, waiting on the host, with
 * promise jobs queued or code compiled at run time included), into output, from its start; the
 * session is unchanged and runs on. request may be NULL (defaults). OK: output->length is the
 * offload's length. LIMIT: output->length is the capacity it needs (offload again into one that
 * large), or 0 when the collection first had no room. UNSUPPORTED: the session holds shared
 * memory. INVALID: a trapped session, or output
 * missing or overlapping the session's workspace or the engine's buffers. Step views of the engine
 * end, as after ta_tinyscript_collect. */
ta_tinyscript_status ta_tinyscript_session_offload(ta_tinyscript_session *session,
                                                   const ta_tinyscript_offload_request *request,
                                                   ta_tinyscript_buffer *output);
typedef struct {
    const ta_tinyscript_program *program;     /* Borrowed; outlives the session; the offload's program. */
    ta_tinyscript_engine *engine;             /* Borrowed; outlives the session. */
    ta_tinyscript_buffer workspace;           /* As ta_tinyscript_session_request's. */
    const ta_tinyscript_time_zone *time_zone; /* Borrowed for the session's life; NULL: UTC. */
    ta_tinyscript_bytes image;                /* The offload, borrowed for the call. */
    const uint8_t *scope_key;                 /* The offload's, 32 bytes, or NULL; borrowed for the call. */
    uint32_t slot_count;                      /* 0: the offload's; else it must be the offload's. */
    uint32_t flags;                           /* 0. */
} ta_tinyscript_reload_request;
/* A new session from an offload, in the state it was offloaded in, its request ids and its
 * input included. OK; STALE: another program, runtime build, format or scope key (diagnostic says
 * which); INVALID: bytes damaged, or a request that does not fit them: an image overlapping the
 * workspace or the engine's memory, an engine without a compile cache for an offload with code
 * compiled at run time or other realms, or one allowing fewer frames than its run has; LIMIT: no
 * room in the heap or the compile cache, or code compiled at run time that must move to other
 * literal references while a paused lane without a type holds a number among them; nothing on the
 * engine changed (its sessions, the one it ran and its compile cache stay as they were).
 * diagnostic may be NULL; its message is static. */
ta_tinyscript_status ta_tinyscript_session_reload(const ta_tinyscript_reload_request *request,
                                                  ta_tinyscript_session **session,
                                                  ta_tinyscript_diagnostic *diagnostic);

/* A call of an export with argument_count arguments, from one of: slots, the session's slot
 * indices; values, copied before ta_tinyscript_call returns; cbor_args, a CBOR array of the value
 * table's values (read through the engine's scratch). An empty name runs the module start alone
 * (DONE at once once it ran). The first call of a session runs the module start before the export.
 * A rejected call preserves the preceding result, but a run its fuel stopped is abandoned first
 * (ta_tinyscript_run). Job boundaries are explicit. Then drive run/reply/resume. */
typedef struct {
    ta_tinyscript_bytes name;
    const uint32_t *slots;
    uint32_t argument_count;
    const ta_tinyscript_value *values;
    ta_tinyscript_bytes cbor_args;
} ta_tinyscript_call_request;
ta_tinyscript_status ta_tinyscript_call(ta_tinyscript_session *session, const ta_tinyscript_call_request *request);

/* Run the call for at most fuel instructions. YIELD means the fuel ran out: run again to continue
 * where it stopped, or abandon the stopped run with a new call, or with any other call that needs
 * the session between calls (write_slot, bind_global, write_cbor_slot, read_cbor_slot,
 * read_globals, write_globals). An abandoned run is unwound as an uncaught exception would be, but
 * no guest code runs: no finally block, no iterator's return; a native it paused is dropped, and a
 * generator whose body was running reads as completed. Writes the stopped run made to the heap
 * stay, as with a script that threw. A stopped module start leaves the start failed (TRAP). */
ta_tinyscript_status ta_tinyscript_run(ta_tinyscript_session *session, uint64_t fuel,
                                      ta_tinyscript_step *step);
/* Accept a CBOR response to the pending effect. Malformed or stale replies
 * return INVALID without consuming the request. */
ta_tinyscript_status ta_tinyscript_reply(ta_tinyscript_session *session, ta_tinyscript_bytes message);

typedef enum {
    TA_TINYSCRIPT_NEXT,
    TA_TINYSCRIPT_RETURN,
    TA_TINYSCRIPT_THROW,
} ta_tinyscript_resume_kind;

/* The completion a SUSPENDED run resumes with: kind (ta_tinyscript_resume_kind), the request of the
 * step it suspended with, and the value: value, or with value NULL the value table's CBOR in cbor
 * (read through the engine's scratch), or with neither undefined. NEXT is the value the yield gives.
 * RETURN and THROW act where the yield is when a try guards it (its finally blocks run, a catch
 * takes the throw); otherwise they end the call as DONE with the value as its result, or THROWN with
 * it thrown. Values are copied before this call returns. */
typedef struct {
    uint32_t kind;
    uint64_t request;
    const ta_tinyscript_value *value;
    ta_tinyscript_bytes cbor;
} ta_tinyscript_resume_request;
ta_tinyscript_status ta_tinyscript_resume(ta_tinyscript_session *session,
                                         const ta_tinyscript_resume_request *request);
/* Unwind the call in flight, as an abandoned run is (ta_tinyscript_run): one its fuel stopped
 * (YIELD), one paused on an effect (EFFECT, NOTIFY), a module start waiting on async replies
 * (WAITING), or a suspended generator (SUSPENDED). No guest code runs: no finally block, no
 * iterator's return. Async requests already handed out stay in flight; their replies are still
 * taken. A cancelled module start leaves the start failed (TRAP). The session is then between
 * calls with no result. OK as well, changing nothing, when no call is in flight. */
ta_tinyscript_status ta_tinyscript_cancel(ta_tinyscript_session *session);

/* Run the promise jobs a call left queued. Each call drains its jobs at its end, as HTML's microtask
 * checkpoint after a script does, but a drain starts a job only while an eighth of the run's fuel is
 * left, so a run that would run out ends between jobs and keeps the rest queued, in order. Call this
 * between calls, at the embedder's next stable point and before the session's next event: OK starts
 * the jobs as a call of their own, which ta_tinyscript_run drives like any call (with its own fuel;
 * DONE once the jobs it started are done, maybe with more left: call again). That DONE keeps the
 * preceding call's result, if it had one, so read_result and read_settled read it again (an async
 * main's promise, settled by a timer whose reply queued the jobs). DONE
 * means no job is queued: nothing ran, and the preceding result stays. A run stopped on its fuel is
 * abandoned first (ta_tinyscript_run); INVALID refuses it while a call is suspended or waits on an
 * effect. LIMIT: the driver could not start, and the jobs stay queued. */
ta_tinyscript_status ta_tinyscript_run_jobs(ta_tinyscript_session *session);
/* End the current JavaScript job after a generator yields or the entry
 * returns or throws. Releases WeakRef keep-alives. Collection is separate.
 * A fuel pause or a pending synchronous host call is still inside the job. */
ta_tinyscript_status ta_tinyscript_end_job(ta_tinyscript_session *session);

typedef struct {
    size_t before_bytes, after_bytes; /* Payload plus handle slots. */
    uint32_t live_handles;
} ta_tinyscript_collection;
/* Collect between execution slices, including while parked on an effect or yield. The plan is laid
 * out in the engine's storage or allocator; LIMIT, without either room, leaves the session intact.
 * A parked request stays parked, but its message is not kept: read or copy step.message before
 * collecting; the next run gives it back empty. */
ta_tinyscript_status ta_tinyscript_collect(ta_tinyscript_session *session, ta_tinyscript_collection *result);

/* Read a DONE result or an uncaught THROWN payload. For byte-valued results, storage.length reports the
 * required size on LIMIT. Retry with a larger buffer without rerunning. */
ta_tinyscript_status ta_tinyscript_read_result(const ta_tinyscript_session *session,
                                              ta_tinyscript_buffer *storage,
                                              ta_tinyscript_value *value);
/* A DONE call's result, a SUSPENDED call's yielded value or a THROWN call's thrown value, as the
 * value table's CBOR, written to output as ta_tinyscript_read_cbor_slot writes a slot's value:
 * records with text keys and dense arrays; NaN, the infinities and -0 as floats, BigInts as tags 2
 * and 3, undefined as simple value 23. A DONE promise result that is fulfilled (an async function's,
 * once its jobs ran) gives its value. A thrown Error reads as a map of its enumerable own properties:
 * new RangeError("boom") is the empty map, since its message is not enumerable and its name is
 * inherited; ta_tinyscript_read_exception reads those. UNSUPPORTED: a value outside the table (a
 * function, a symbol, a pending or rejected promise, a cycle). INVALID: no such value. LIMIT:
 * output->length is the capacity the value needs (read again into one that large, without
 * rerunning), or 0 when the engine's host scratch is too small for it. */
ta_tinyscript_status ta_tinyscript_read_result_cbor(ta_tinyscript_session *session, ta_tinyscript_buffer *output);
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
/* Read the uncaught exception of a THROWN session. storage.length reports the size name and
 * message need on LIMIT; retry with a larger buffer without rerunning. */
ta_tinyscript_status ta_tinyscript_read_exception(const ta_tinyscript_session *session,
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
ta_tinyscript_status ta_tinyscript_read_settled(const ta_tinyscript_session *session,
                                               ta_tinyscript_buffer *storage,
                                               ta_tinyscript_settled *settled);

/* Between calls, copy a primitive into a slot. NULL releases the previous
 * value and sets the slot to undefined. */
ta_tinyscript_status ta_tinyscript_write_slot(ta_tinyscript_session *session, uint32_t slot,
                                              const ta_tinyscript_value *value);
ta_tinyscript_status ta_tinyscript_save_result(ta_tinyscript_session *session, uint32_t slot);
/* Install or update a host-owned, non-enumerable global between calls.
 * The name slot holds a string. The value is copied by identity and stays
 * rooted when its input slot is reused. Existing guest properties and
 * standard global constants cannot be replaced by this operation. */
ta_tinyscript_status ta_tinyscript_bind_global(ta_tinyscript_session *session, uint32_t name_slot, uint32_t value_slot);
/* Exchange one definite-length CBOR data value between calls, through the engine's scratch.
 * Records use text keys. Arrays, UTF-8 strings, Numbers, tagged BigInts, booleans, null and
 * undefined retain their JavaScript types. A rejected import preserves both the slot and the
 * preceding call result. message and output are the caller's, disjoint from the session. LIMIT from
 * a read: output->length is the capacity the value needs (read again into one that large), or 0 when
 * the engine's host scratch is too small for it; from a write, the host scratch is. */
ta_tinyscript_status ta_tinyscript_write_cbor_slot(ta_tinyscript_session *session, uint32_t slot,
                                                  ta_tinyscript_bytes message);
ta_tinyscript_status ta_tinyscript_read_cbor_slot(ta_tinyscript_session *session, uint32_t slot,
                                                 ta_tinyscript_buffer *output);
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
 * UTF-8 name in refused when it fits (its length the name's either way; refused NULL: the name is not
 * wanted). LIMIT: output->length is the capacity the map needs (read again into one that large), or
 * 0 when the engine's host scratch is too small for it. ES module bindings, session slots,
 * closures and suspended frames are not part of it. */
ta_tinyscript_status ta_tinyscript_read_globals(ta_tinyscript_session *session, ta_tinyscript_buffer *output,
                                               ta_tinyscript_buffer *refused);
/* That map back, between calls, into a session whose scripts' declare entries ran: each "g" pair a
 * data property of the global object (refused over a built-in or a host-owned global), each "l"
 * pair's value into the uninitialized lexical binding of that name and kind, which must exist.
 * INVALID refuses a message that does not fit; the session may then hold some of its bindings. */
ta_tinyscript_status ta_tinyscript_write_globals(ta_tinyscript_session *session, ta_tinyscript_bytes message);

/* CBOR (RFC 8949) as the host protocol writes and reads it (spec/host-protocol.xml): definite
 * lengths, minimal heads, UTF-8 text, one item with nothing after it. A C host needs no other CBOR
 * library to answer requests, build call arguments or read results. Freestanding, no allocation: a
 * reader is a cursor over the caller's message, whose items' text and bytes are views into it, and a
 * writer writes into the caller's buffer. */
typedef enum {
    TA_TINYSCRIPT_CBOR_UNSIGNED = 1, /* value: the integer, 0 to 2^64 - 1. */
    TA_TINYSCRIPT_CBOR_NEGATIVE,     /* value: n, for the integer -1 - n. */
    TA_TINYSCRIPT_CBOR_BYTES,        /* bytes: a view into the message; count: its length. */
    TA_TINYSCRIPT_CBOR_TEXT,         /* The same, valid UTF-8. */
    TA_TINYSCRIPT_CBOR_ARRAY,        /* count: its items, which follow it, each with its own. */
    TA_TINYSCRIPT_CBOR_MAP,          /* count: its pairs; each key, then its value, follow it. */
    TA_TINYSCRIPT_CBOR_TAG,          /* value: the tag; the tagged item follows it. */
    TA_TINYSCRIPT_CBOR_SIMPLE,       /* value: a ta_tinyscript_cbor_simple. */
    TA_TINYSCRIPT_CBOR_FLOAT,        /* value: the binary64's bits (binary16 and binary32 widened). */
} ta_tinyscript_cbor_kind;
typedef enum {
    TA_TINYSCRIPT_CBOR_FALSE = 20, TA_TINYSCRIPT_CBOR_TRUE, TA_TINYSCRIPT_CBOR_NULL, TA_TINYSCRIPT_CBOR_UNDEFINED,
} ta_tinyscript_cbor_simple;
/* Containers and tags nested deeper are INVALID. */
typedef enum { TA_TINYSCRIPT_CBOR_DEPTH = 64 } ta_tinyscript_cbor_limit;

/* An item: its kind, value and count as ta_tinyscript_cbor_kind says, its text or bytes, and the
 * containers and tags around it. */
typedef struct {
    uint32_t kind;
    uint32_t count;
    uint64_t value;
    ta_tinyscript_bytes bytes;
    uint32_t depth;
} ta_tinyscript_cbor_item;

/* A cursor over one item of the caller's message, read in pre-order and checked as it goes. */
typedef struct {
    ta_tinyscript_bytes message;
    size_t at;
    uint32_t depth;
    uint32_t status; /* The first error, which every later read answers. */
    uint64_t remaining[TA_TINYSCRIPT_CBOR_DEPTH + 1];
} ta_tinyscript_cbor_reader;
void ta_tinyscript_cbor_reader_init(ta_tinyscript_cbor_reader *reader, ta_tinyscript_bytes message);
/* The next item: OK; DONE once the item is read whole and nothing follows it; INVALID for what the
 * protocol refuses (indefinite lengths, a head longer than it need be, text that is not UTF-8, a simple
 * value other than false, true, null and undefined, nesting past the limit, bytes after the item). */
ta_tinyscript_status ta_tinyscript_cbor_read(ta_tinyscript_cbor_reader *reader, ta_tinyscript_cbor_item *item);

/* A message read whole into the caller's items, in the reader's order. */
typedef struct {
    ta_tinyscript_bytes message;
    ta_tinyscript_cbor_item *items;
    uint32_t capacity;
    uint32_t count;
} ta_tinyscript_cbor_document;
/* OK; LIMIT: count is the items it needs, so one retry with that capacity reads it; INVALID as
 * ta_tinyscript_cbor_read, with count 0. */
ta_tinyscript_status ta_tinyscript_cbor_decode(ta_tinyscript_cbor_document *document);
/* The index past the item at `at` and the items inside it; UINT32_MAX when `at` is past the items. */
uint32_t ta_tinyscript_cbor_next(const ta_tinyscript_cbor_document *document, uint32_t at);
/* In the map at `map`, the index of the value whose key is the text `key` (UTF-8); UINT32_MAX when
 * none is, or `map` is no map. */
uint32_t ta_tinyscript_cbor_member(const ta_tinyscript_cbor_document *document, uint32_t map, ta_tinyscript_bytes key);

/* A writer of one item into output, from its start: output->length counts what the item takes, also
 * past capacity, where nothing is written. A container's count is given as it opens. */
typedef struct {
    ta_tinyscript_buffer *output;
    uint32_t status;
    uint32_t depth;
    uint32_t items;
    uint64_t remaining[TA_TINYSCRIPT_CBOR_DEPTH + 1];
} ta_tinyscript_cbor_writer;
void ta_tinyscript_cbor_writer_init(ta_tinyscript_cbor_writer *writer, ta_tinyscript_buffer *output);
void ta_tinyscript_cbor_write_array(ta_tinyscript_cbor_writer *writer, uint32_t items);
void ta_tinyscript_cbor_write_map(ta_tinyscript_cbor_writer *writer, uint32_t pairs);
void ta_tinyscript_cbor_write_text(ta_tinyscript_cbor_writer *writer, ta_tinyscript_bytes text); /* UTF-8. */
void ta_tinyscript_cbor_write_bytes(ta_tinyscript_cbor_writer *writer, ta_tinyscript_bytes bytes);
void ta_tinyscript_cbor_write_unsigned(ta_tinyscript_cbor_writer *writer, uint64_t value);
/* The integer -1 - n. */
void ta_tinyscript_cbor_write_negative(ta_tinyscript_cbor_writer *writer, uint64_t n);
/* A Number as the engine writes one: a safe integer (not -0) as an integer, any other as binary64,
 * every NaN as the quiet NaN 0x7ff8000000000000. */
void ta_tinyscript_cbor_write_number(ta_tinyscript_cbor_writer *writer, double number);
void ta_tinyscript_cbor_write_simple(ta_tinyscript_cbor_writer *writer, uint32_t simple); /* ta_tinyscript_cbor_simple. */
void ta_tinyscript_cbor_write_tag(ta_tinyscript_cbor_writer *writer, uint64_t tag);
/* OK when output holds one whole item; LIMIT: output->length is the capacity it needs (write it
 * again into one that large); INVALID, before LIMIT: text that is not UTF-8, a simple value outside
 * the enum, more items than a container declared or than one, fewer, or more than
 * TA_TINYSCRIPT_CBOR_DEPTH nested containers and tags (an empty one counts), as the reader's limit. */
ta_tinyscript_status ta_tinyscript_cbor_writer_end(const ta_tinyscript_cbor_writer *writer);

/* The host protocol's frames: [0, id, method, arguments] a request, [1, id, method, arguments]
 * an async request, [2, id, value] a reply, [3, id, error] a thrown reply, [4, method, arguments] a
 * notification. */
typedef enum {
    TA_TINYSCRIPT_FRAME_REQUEST, TA_TINYSCRIPT_FRAME_ASYNC_REQUEST, TA_TINYSCRIPT_FRAME_REPLY,
    TA_TINYSCRIPT_FRAME_THROWN, TA_TINYSCRIPT_FRAME_NOTIFICATION,
} ta_tinyscript_frame_kind;
/* A frame: its kind, its id (0 for a notification), its method, and the CBOR of its arguments
 * array or its value, views into the message it was read from. */
typedef struct {
    uint32_t kind;
    uint64_t id;
    ta_tinyscript_bytes method;
    ta_tinyscript_bytes arguments;
    ta_tinyscript_bytes value;
} ta_tinyscript_cbor_frame;
/* A step's message or a reply, checked as the engine checks a frame: OK, or INVALID. */
ta_tinyscript_status ta_tinyscript_cbor_read_frame(ta_tinyscript_bytes message, ta_tinyscript_cbor_frame *frame);
/* A frame's head: its array, kind, id and method (arguments and value are not read). The writer then
 * takes the frame's last item: a request's arguments array, a reply's value, a thrown reply's error. */
void ta_tinyscript_cbor_write_frame(ta_tinyscript_cbor_writer *writer, const ta_tinyscript_cbor_frame *frame);

#ifdef __cplusplus
}
#endif

#endif
