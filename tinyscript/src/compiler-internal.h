/* Private compiler interface: the reader, programs, function bodies, expressions and the functions
 * compiler modules share. */
#ifndef TA_TINYSCRIPT_COMPILER_INTERNAL_H
#define TA_TINYSCRIPT_COMPILER_INTERNAL_H

#include "internal.h"
#include "bigint.h"
#include "number.h"
#include "instructions.inc"
#include "resolve.h"

/* Where a diagnostic points: a byte of a source, with the compilation that reports it and the
 * source's facts. */
typedef struct {
    ta_compilation *compilation;
    const ta_source_facts *source;
    uint32_t source_index;
    uint32_t offset;
} ta_place;


/* What an import or export names, once followed through re-exports: a
 * module binding, a top-level function, or only a TypeScript type. */
enum { TA_RESOLVED_NONE, TA_RESOLVED_VALUE, TA_RESOLVED_TYPE, TA_RESOLVED_AMBIGUOUS,
       TA_RESOLVED_LIMIT /* The compilation's arena ran out following re-exports. */ };
typedef struct {
    union {
        const ta_module_binding *binding;
        const ta_ts_declaration *type; /* For TA_RESOLVED_TYPE: the declaring record, when unique. */
    };
    uint32_t function;
    uint8_t kind;
} ta_resolution;

typedef struct {
    uint32_t source;
    uint32_t target;
    ta_bytes original;
    ta_bytes name;
    ta_resolution resolved; /* Filled once the inventory is complete. */
    uint32_t offset; /* Its specifier's start, where a resolution error is reported. */
    uint32_t binding; /* The start of the name it binds in its source: its resolved binding's. */
    bool namespace_unused; /* Still a declaration for duplicate checks, but needs no namespace object. */
} ta_import;

/* An export that is not a declaration's own: export {local as name},
 * export {original as name} from target, export * from target (an empty
 * name), and the names of exported TypeScript types. A namespace export
 * names its target's namespace module, whose binding is "namespace". */
typedef struct ta_export_entry {
    struct ta_export_entry *next;
    uint32_t source;
    uint32_t target; /* UINT32_MAX for a local export. */
    ta_bytes name, local;
    ta_resolution resolved; /* Linked value of a named re-export. */
    uint32_t offset; /* Its specifier's or statement's start, where a resolution error is reported. */
    bool type;
    const ta_ts_declaration *forward; /* An erased type re-export has no local binding. */
} ta_export_entry;

typedef struct ta_call_site {
    struct ta_call_site *previous;
    union {
        uint8_t *operand; /* WASM: LEB in the code buffer, width bytes. */
        uint32_t op_offset; /* Bytecode: little-endian aux field in the owner's payload. */
    };
    uint32_t function;
    uint32_t resolved; /* Linked index including imports, also consumed by WASM root facts. */
    uint32_t owner; /* Physical index in program->functions of the calling body. */
    uint8_t width; /* WASM: reserved LEB bytes; 0 for a direct call's fixed two. */
    bool intrinsic; /* The target is an intrinsic import, not a function. */
} ta_call_site;

/* A source position from a selected instruction ordinal to the next site (tinyscript.positions):
 * the token at byte `offset` of source `source`. `at` keeps code order and function membership;
 * the ordinal is captured during selection, before any final body rewrite. */
typedef struct ta_position_site {
    struct ta_position_site *previous;
    uint8_t *at;
    uint32_t source, offset, ordinal;
} ta_position_site;

/* A source position in Backend A register bytecode (serialized into tinyscript.bc-positions). */
typedef struct ta_bc_position_site {
    struct ta_bc_position_site *previous;
    uint32_t owner; /* 0-based index in program->functions */
    uint32_t rpc; /* Register bytecode instruction ordinal */
    uint32_t source, offset;
} ta_bc_position_site;

typedef struct {
    ta_bytes name;
    uint32_t binding; /* The resolved declaration, or TA_RESOLVE_NONE for a synthetic capture. */
} ta_capture;

enum { TA_FIELD_DECORATED = 1, TA_FIELD_EXTRA };

typedef struct ta_class_field {
    struct ta_class_field *next;
    uint32_t index, after, initializer;
    /* An auto-accessor's (accessor x, decorators proposal): its getter's and setter's closures,
     * one-based, over hidden storage the field's entry holds; 0 for any other field. */
    uint32_t getter, setter;
    /* A decorated class's (decorators proposal): TA_FIELD_DECORATED for a decorated field or
     * auto-accessor, whose value passes through its decorators' initializers, its element record
     * the entry after its own (it takes two); TA_FIELD_EXTRA for an entry that runs its placement's
     * extra initializers, first after the brand, its key the class's decorator record; else 0. */
    uint8_t decorated;
    uint8_t kind;
    bool brand; /* The class's private brand: its table's first entry, added before its fields. */
} ta_class_field;

/* A class element's private name (ECMA-262 15.7.3, PrivateBoundIdentifiers): its key's start byte,
 * whether it is static, what it declares (TA_PRIVATE_*) and, for an accessor, TA_METHOD_GET or _SET. */
typedef struct { uint32_t key; bool is_static; uint8_t kind, accessor; } ta_private_declaration;

typedef struct {
    ta_function source;
    ta_class_field *fields;
    uint32_t site; /* One past the start byte of the node that makes it (ta_closure_at), 0 for none. */
    uint32_t owner, after, capture_count, capture_capacity, named_class;
    ta_capture *captures;
    bool arrow, expression, declaration, implicit_derived, method, home, initializer, static_block;
    /* An auto-accessor's getter or setter (TA_METHOD_GET or _SET), its body made by the compiler:
     * its text the field's, its one capture the storage's private name (accessor.storage). */
    uint8_t auto_accessor;
    uint8_t frame_uses; /* TA_FRAME_*: what its own code and its arrows' use of the frame. */
    bool names_this; /* An arrow whose code, or its arrows', reads this. */
    bool arrow_arguments; /* An arrow whose code, or its arrows', names arguments. */
    /* A direct eval's code (linked.c's $tinyscript$eval): it reaches its caller's arguments object
     * and new.target as an arrow reaches its function's, through cells. */
    bool eval_frame;
} ta_lexical;

typedef struct ta_module_step {
    struct ta_module_step *next;
    const ta_module_binding *binding;
    uint32_t begin, end;
    bool pattern; /* A declarator whose target is a pattern. */
} ta_module_step;

typedef struct ta_dependency {
    struct ta_dependency *next;
    uint32_t source;
    ta_bytes specifier; /* A type-only edge can share this loaded module without requesting it. */
} ta_dependency;

typedef struct {
    ta_module_step *first, *last;
    ta_dependency *dependency, *last_dependency;
    bool awaits; /* The module's top level awaits ([[HasTLA]], ta_top_level_await). */
    /* A module evaluated only when an import() asks for it (ta_plan_dynamic_imports): one-based, its
     * evaluator function and the global that marks it evaluated; 0 for a module the start evaluates. */
    uint32_t evaluator, evaluated;
    /* A "<name>#deferred" module's (import defer): name's source, one-based, which the start loads
     * and links as it does an import's but leaves to the deferred namespace to evaluate; else 0. */
    uint32_t deferred;
    /* A module in an import defer's graph: one-based globals marking its evaluation begun and done,
     * which ReadyForSyncExecution reads; and for the deferred module itself, one-based, the function
     * that answers it (TA_EVALUATOR_READY). 0 elsewhere. */
    uint32_t entered, finished, ready;
    /* A module in a deferred namespace's graph whose evaluator is async only because what it imports
     * awaits: one-based, the evaluator a read of the namespace calls, which runs it synchronously,
     * those awaiting ones being settled by then, and the function holding its steps, which both
     * evaluators call (ta_deferred_evaluators). 0 elsewhere. */
    uint32_t synchronous, steps;
    /* A module in an import cycle of async evaluators: one-based, the member whose evaluator records
     * the member the cycle was entered at (ta_async_cycles); 0 elsewhere. */
    uint32_t async_cycle;
    bool eager; /* The start evaluates it: the entry's imports reach it (ta_plan_async_start). */
    /* An eager one's place in the start's order (one-based, post-order) and the module its import
     * cycle was entered at (one-based; itself outside a cycle), whose evaluation ends the cycle's. */
    uint32_t order, cycle;
    const char *link_error; /* A module only an import() reaches that does not link: why (ta_link_error). */
    ta_tinyscript_diagnostic early; /* An early error found reading the module, kept until its reach is known. */
    bool has_early;
    /* An import of the module names no module the program can have: the status its refusal had, or
     * TA_TINYSCRIPT_OK. Only an import() reaching it, the error is a load error, not a link error. */
    ta_tinyscript_status unloaded;
} ta_module_plan;

/* An import() of a module (ECMA-262 13.3.10): where it is, and the namespace module of what it loads. */
typedef struct ta_dynamic_import {
    struct ta_dynamic_import *next;
    uint32_t source, offset;
    /* The generated namespace module of the imported module; TA_IMPORT_MISSING: a source the request
     * lacks; TA_IMPORT_COMPUTED: a specifier that is not a string literal, resolved when it runs
     * among the program's modules (ta_computed_import_targets). */
    uint32_t namespace;
    /* The type its options name (an object literal's): 0 none, 1 "json", 2 "text", 3 "bytes"; the
     * namespace is then the JSON, text or bytes module's. A computed one's: 1 for import.defer(). */
    uint8_t type;
    /* An import defer statement's: its namespace is read synchronously, when its module is ready
     * (the deferred module's ready function), not in a job the import() queues. */
    bool deferred;
} ta_dynamic_import;

/* TA_IMPORT_SOURCE: import.source(), which loads no namespace; type is 1 when the specifier names
 * a module (a source text module, which has no source phase: a SyntaxError), 0 when it names none,
 * 2 for "<module source>", the host's one module source (tinyscript:module-source). */
static const uint32_t TA_IMPORT_MISSING = UINT32_MAX, TA_IMPORT_COMPUTED = UINT32_MAX - 1, TA_IMPORT_SOURCE = UINT32_MAX - 2;

/* A call site's target before linking: a function's index, UINT32_MAX for
 * a construction, or a dispatch. */
enum { TA_CALL_DISPATCH = 0x40000000 };
/* A stable captured callee's call by its name (ta_stable_closures): TA_CALL_CLOSURE plus the index
 * of the closure its binding holds (its one-based id minus one), with a known-count dispatch's
 * operands (the receiver, undefined; the closure; the arguments). Its target is the closure's own
 * table slot, so no slot is looked up: WebAssembly passes the slot to a closure adapter of the
 * call's count (TA_CALL_ADAPTER plus the count, ta_build_closure_adapters), which pads the lanes
 * and calls the slot's generic entry through the table; register bytecode makes the dispatch
 * call, whose call site cache already reaches the entry without the dispatch driver. */
enum { TA_CALL_CLOSURE = 0x20000000, TA_CALL_ADAPTER = 0x30000000, TA_CLOSURE_ADAPTERS = TA_SOURCE_PARAMETERS + 1 };
/* Whether a call's target is a closure's (TA_CALL_CLOSURE), and an adapter's (TA_CALL_ADAPTER). */
static inline bool ta_call_closure(uint32_t target)
{
    return target >= TA_CALL_CLOSURE && target < TA_CALL_ADAPTER;
}
static inline bool ta_call_adapter(uint32_t target)
{
    return target >= TA_CALL_ADAPTER && target < TA_CALL_DISPATCH;
}
/* Symbolic requirements of surviving machine calls, independent of either target's fixups. */
enum { TA_CODE_NEEDS_DISPATCH = 1, TA_CODE_NEEDS_CONSTRUCT = 2 };
/* A JSON call's operator carries its route above the intrinsic: the guest body directly, or the
 * native call with the guest body when it returns null (d-json-guest). */
enum { TA_JSON_GUEST = 0x100, TA_JSON_FALLBACK = 0x200 };

typedef struct ta_compiled_pattern {
    struct ta_compiled_pattern *next;
    ta_bytes source; /* UTF-8 bytes for compilation and duplicate detection. */
    uint32_t spelling, descriptor;
    bool fold, string_argument;
    uint32_t flags, record; /* The ta_regexp_flag set; the program's index in tinyscript.regexp. */
    ta_bytes program;
} ta_compiled_pattern;

/* A generated namespace module's exports, in code-unit order (d-namespace-object): the plan
 * ta_namespace_text makes, filled by ta_collect_namespaces with each export's key and binding. */
typedef struct {
    uint32_t key; /* The name's UTF-16 record in the image's data. */
    uint32_t binding, flag; /* One-based global indices: the binding and its TDZ flag; 0 for none. */
    uint32_t function; /* A function's definition index, or UINT32_MAX for a binding. */
    uint8_t type;
} ta_namespace_export;

typedef struct ta_namespace_plan {
    struct ta_namespace_plan *next;
    uint32_t module, target, index, count;
    ta_bytes *names;
    ta_namespace_export *exports;
    bool reachable;
} ta_namespace_plan;

/* An interned literal: its record's one-based offset in the program's data (0: empty) and hash. */
typedef struct { uint32_t offset, hash; } ta_literal_slot;

/* One function value use: the physical body that made it and the definition or closure it names. */
typedef struct ta_value_use {
    struct ta_value_use *previous;
    uint32_t owner; /* Physical index in program->functions. */
    uint32_t target; /* Definition or closure index (program->definitions + closure). */
    ta_namespace_plan *namespace_plan; /* A namespace use owns all its function exports together. */
} ta_value_use;

typedef struct ta_program ta_program;
struct ta_tree_unit;

/* Cross-function specializations, planned after linked facts and before body scheduling. A
 * call-site plan is keyed by (source, resolved call index, target); identical plans for the
 * same target share one private specialized body (variant). The original typed and generic
 * ABIs stay untouched for every caller that does not use the plan. */
enum { TA_SPECIALIZATION_RECORD = 1u << 0, TA_SPECIALIZATION_CALLBACK = 1u << 1,
       TA_SPECIALIZATION_RESULT = 1u << 2 };
enum { TA_SPECIALIZATION_CONSUMER_NONE = 0, TA_SPECIALIZATION_CONSUMER_DESTRUCTURE = 1,
       TA_SPECIALIZATION_CONSUMER_MEMBER_READ = 2, TA_SPECIALIZATION_CONSUMER_LOCAL_MEMBER_READ = 3,
       TA_SPECIALIZATION_CONSUMER_RETURN = 4 };
enum { TA_SPECIALIZATION_NO_SLOT = 0xff };

typedef struct { uint32_t binding, source; } ta_callback_capture;
typedef struct {
    uint8_t parameter;            /* One-based formal ordinal in the helper target. */
    uint32_t formal_binding;      /* Resolved binding identity of that formal. */
    uint32_t callback_source;     /* Resolved source containing the callback expression. */
    uint32_t callback_start;      /* Start byte of the callback expression in callback_source. */
    uint32_t callback_closure;    /* One-based closure id of the callback, or 0. */
    uint32_t callback_entry;      /* Private ta_function index for the callback entry variant. */
    uint8_t callback_parameters;  /* Declared parameter count of the callback. */
    uint8_t environment_base;     /* First hidden environment argument in the helper variant ABI. */
    uint8_t environment_count;    /* Capture count. */
    uint8_t capture_count;
    ta_callback_capture *captures;
} ta_callback_specialization;

/* A helper's callback-capable formals, analyzed once per target before edges are planned. */
typedef struct {
    uint8_t state; /* 0 uncomputed, 1 usable, 2 unusable. */
    uint8_t count;
    uint8_t parameters[TA_SOURCE_PARAMETERS];
    uint32_t bindings[TA_SOURCE_PARAMETERS];
} ta_callback_target;

/* One call edge's known callback arguments, keyed by source and resolved call index. */
typedef struct ta_callback_edge {
    struct ta_callback_edge *next;
    uint32_t source, call, target;
    uint8_t callback_count;
    ta_callback_specialization *callbacks;
} ta_callback_edge;

/* Sparse cache of a helper's callback-capable formals, keyed by target definition. */
typedef struct {
    uint32_t target;
    ta_callback_target *info;
} ta_callback_target_entry;

typedef struct {
    const struct ta_tree_unit *unit;
    ta_program *program;
    ta_callback_target_entry *entries;
    uint32_t count, capacity;
    bool failed;
} ta_callback_target_cache;

const ta_callback_target *ta_callback_target_for(ta_callback_target_cache *cache, uint32_t target);

typedef struct {
    uint8_t count;                    /* 0 = none; 2..TA_LITERAL_FIELDS = private multi-result. */
    uint8_t types[TA_LITERAL_FIELDS]; /* IR result type per field, field/layout order. */
    const ta_image_layout *layout;    /* Field keys/order of the returned private record. */
} ta_result_specialization;

typedef struct {
    uint8_t consumer;                 /* TA_SPECIALIZATION_CONSUMER_* */
    uint8_t consumed;                 /* Number of consumed fields (0 for none). */
    uint8_t fields[TA_LITERAL_FIELDS];/* Layout ordinal for each consumed field, consumer order. */
    uint32_t member;                  /* Layout ordinal for consumer==MEMBER_READ. */
} ta_result_consumer;

typedef struct {
    uint32_t call;                    /* Resolved call index in the variant's source function. */
    uint32_t target;                  /* Callee source definition. */
    uint32_t definition;              /* Callee variant definition in program->functions. */
} ta_specialization_forward;

typedef struct ta_specialization_variant {
    uint32_t source;                  /* Original source definition index. */
    uint32_t definition;              /* Private ta_function index in program->functions. */
    uint32_t cost;                    /* Resolved work cost of the source body. */
    uint64_t key;                     /* Component signature; equal keys share this body. */
    uint8_t source_parameter_count;   /* Source parameters in slots 0..source_parameter_count-1. */
    uint8_t parameter_count;          /* Full variant ABI parameter count. */
    uint8_t source_parameter_types[TA_MAX_PARAMETERS];
    uint8_t parameter_types[TA_MAX_PARAMETERS];
    const ta_ts_summary *record_shapes[TA_MAX_PARAMETERS]; /* Split record parameter shape, else NULL. */
    uint8_t record_bases[TA_MAX_PARAMETERS]; /* Hidden field slot base, or TA_SPECIALIZATION_NO_SLOT. */
    uint8_t record_optional[TA_MAX_PARAMETERS]; /* Source record parameter may be omitted. */
    uint8_t record_needs_present[TA_MAX_PARAMETERS]; /* A plain member read needs the argument present. */
    uint8_t record_presence[TA_MAX_PARAMETERS]; /* Hidden boolean slot for an optional record arg, or NO_SLOT. */
    uint32_t record_used[TA_MAX_PARAMETERS]; /* Summary fields the target reads (bits by field ordinal). */
    ta_callback_specialization *callbacks; /* Callback component (cc54), count in callback_count. */
    uint8_t callback_count;
    ta_specialization_forward *forwarding; /* Outgoing callback forwarding calls, by source call. */
    uint32_t forwarding_count;
    uint32_t callback_only;           /* Callback-only variant definition for a joint variant, or UINT32_MAX. */
    uint32_t closure;                 /* One-based closure id for a callback entry variant, else 0. */
    const ta_callback_specialization *callback_entry; /* Callback entry variant's specialization. */
    ta_result_specialization result;  /* Result component (21ef): shape/types for the variant. */
} ta_specialization_variant;

typedef struct ta_call_specialization {
    struct ta_call_specialization *next; /* Distinct shared plans, for lowering scans. */
    ta_callback_specialization *callbacks;
    ta_result_consumer result;        /* Call-site result consumer component. */
    uint32_t target;                  /* Original callee definition index. */
    uint32_t variant;                 /* Private specialized ta_function index. */
    uint8_t flags;                    /* TA_SPECIALIZATION_* components present. */
    uint8_t callback_count;
} ta_call_specialization;

/* Planned specialization state, allocated in scratch only when a plan exists. */
typedef struct ta_specialization_plans {
    ta_call_specialization *call_specializations;
    ta_call_specialization **plans;
    uint32_t plan_count, plan_capacity;
    uint32_t **call_ids;              /* source -> resolved call index -> plan ID + 1 */
    uint32_t *call_counts;
    uint32_t source_count;
    ta_specialization_variant **variants;
    uint32_t variant_count;
} ta_specialization_plans;

typedef struct {
    const ta_program *program;
    uint32_t source, call, target;
} ta_call_specialization_request;

typedef struct {
    const struct ta_tree_unit *unit;
    ta_program *program;
    uint32_t target;
    ta_callback_target *out;
} ta_callback_target_request;

typedef struct {
    ta_callback_target_cache *targets;
    ta_callback_edge **edges;
} ta_callback_plan_request;

typedef struct {
    const ta_program *program;
    const ta_image_layout *layout;
    ta_bytes name;
} ta_specialization_field_query;

bool ta_specialization_plan(ta_compilation *compilation, ta_program *program, const struct ta_tree_unit *unit);
/* The callee variant a specialized helper variant's call forwards its callback formal to, from the
 * forwarding links recorded when the variant was planned. */
typedef struct {
    const ta_program *program;
    const ta_function *caller;
    uint32_t call, target;
} ta_specialization_forward_request;
const ta_specialization_variant *ta_specialization_forwarded(const ta_specialization_forward_request *request);
const ta_call_specialization *ta_call_specialization_at(const ta_program *program, uint32_t source, uint32_t call);
const ta_call_specialization *ta_call_specialization_for(const ta_call_specialization_request *request);
ta_specialization_variant *ta_specialization_variant_create(ta_program *program, uint32_t source, uint32_t cost);
ta_specialization_variant *ta_specialization_variant_create_entry(ta_program *program, uint32_t closure, uint32_t cost);
bool ta_specialization_variant_ready(ta_program *program, ta_specialization_variant *variant);
bool ta_specialization_variant_equal(const ta_specialization_variant *left, const ta_specialization_variant *right);
bool ta_specialization_layout_field(const ta_specialization_field_query *query, uint32_t *field);
bool ta_callback_target_analyze(const ta_callback_target_request *request);
bool ta_callback_plan_edges(const ta_callback_plan_request *request);

typedef struct ta_program {
    ta_module_binding *bindings, *last_binding;
    ta_export_entry *exports, *last_export;
    ta_module_plan *plans;
    uint32_t binding_count, flag_count, start_function;
    uint32_t module_body; /* One-based: the async body a top-level await runs the module steps in, or 0. */
    bool evaluate_modules, script_entries, regex_objects, needs_descriptors;
    ta_compiled_pattern *patterns;
    uint32_t pattern_count;
    ta_bytes regexps; /* tinyscript.regexp's body after its version (ta_image.regexps). */
    ta_namespace_plan *namespaces, *last_namespace;
    uint32_t namespace_count;
    ta_bytes namespace_section; /* tinyscript.namespace's body after its version (ta_image.namespaces). */
    ta_bytes position_section; /* tinyscript.positions's body after its version (ta_image.positions). */
    ta_dynamic_import *dynamic_imports;
    uint32_t import_helper; /* One-based: the generated module whose dynamicImport an import() calls. */
    /* One-based: the generated module whose asyncEvaluate starts an async evaluator once and hands
     * every caller its promise (ta_evaluate_helper); 0 in a program with no async evaluator. */
    uint32_t evaluate_helper;
    uint32_t decorator_helper; /* One-based: the generated module a decorated class calls (imports.c). */
    uint32_t import_refusal; /* One-based: the function an import() after a failed evaluation calls (it traps). */
    uint32_t import_missing; /* One-based: the evaluator of an import() of a source the request lacks (it throws). */
    bool computed_imports; /* An import() names a computed specifier: every module gets a namespace module. */
    /* A direct eval: its code's import() resolves as a computed one of the eval's source does, through
     * the importer the call passes it ($tinyscript$import, ta_tree_direct_eval_call). */
    bool eval_imports;
    bool computed_defers; /* An import.defer() does: every module gets a deferred module too. */
    /* The tables grow in the compilation's arena (ta_grow_table); each
     * capacity counts entries. addressed and table_functions are sized once the closures
     * are known. */
    ta_function *functions;
    ta_import *imports;
    ta_source_facts **sources; /* Each source's facts stay where they are as the table grows. */
    struct ta_class_plan *classes; /* Each class's fields and constructor closures (ta_class_at). */
    uint32_t function_count, function_capacity, import_capacity, closure_capacity, source_capacity;
    uint32_t definitions, closure_count;
    bool uses_promise; /* The program names Promise or async: module evaluation drains jobs. */
    bool dynamic_visitors;
    /* The prescan of the sources' leaves (binding.c): the most arguments a call may pass, and whether
     * the program calls Number and names valueOf or toString. */
    uint32_t scan_arity;
    bool calls_number, names_conversion;
    uint8_t families; /* The intrinsic families it can reach (d-intrinsic-families). */
    bool extended_visitors; /* The program names a member whose bytecode calls back with up to four arguments (ta_wide_visitor_names). */
    ta_lexical **closures;
    uint32_t import_count;
    uint32_t *modules; /* Per source, as are wanted, namespace_module and namespace_target. */
    bool *wanted;
    /* Namespace modules: generated sources that build a module's namespace
     * object. One-based source indices, each way. */
    uint32_t *namespace_module, *namespace_target;
    uint32_t module_count;
    bool input_memory;
    bool export_memory;
    bool exception_tag;
    uint16_t intrinsics[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES];
    uint16_t intrinsic_slots[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES];
    uint32_t intrinsic_count;
    ta_call_site *calls;
    ta_position_site *positions;
    const ta_frame_live *frame_liveness; /* Completed WebAssembly bodies only, in the scratch arena. */
    const ta_root_body *root_bodies;
    uint32_t wasm_undefined_global; /* One-based immutable global after the three host globals; 0: inline. */
    ta_bc_position_site *bc_positions;
    ta_bytes bc_position_section;
    uint32_t target; /* ta_tinyscript_target from compile request */
    bool *addressed; /* Per definition and closure. */
    ta_value_use *value_uses; /* Function value uses, each by the physical body that made it. */
    bool value_uses_full; /* The compilation workspace had no room for a use record. */
    uint32_t *table_functions; /* Per table slot: TA_FIRST_GUEST_SLOT, then each definition and closure. */
    uint32_t table_count;
    uint32_t arity;
    uint32_t dispatch, construct, definition_driver, own_value_driver, iterable_driver;
    uint32_t compact_dispatch[TA_COMPACT_ARITIES];
    uint32_t closure_adapters[TA_CLOSURE_ADAPTERS]; /* One-based function index by count; 0 for none. */
    uint16_t coercions[TA_ALL_INTRINSICS];
    ta_arena *scratch;
    /* The interned UTF-16 records: an open-addressed table of a power-of-two capacity, taken from the
     * arena's top (ta_grow_table) on the first literal and doubled at half full, so a small program
     * needs little and a large bundle keeps deduplicating. Each slot is a one-based offset into data
     * and the record's hash, kept so the table rehashes without reading the records again. */
    ta_literal_slot *literals;
    uint32_t literal_capacity, literal_count;
    uint32_t literal_base; /* Added to every literal reference: nonzero in a linked compilation. */
    uint32_t template_site_count; /* Dense index for linked tagged-template sites ($tinyscript$templates[i]). */
    bool linked; /* Code compiled at run time (ta_compile_call). */
    /* The built-ins' sources (builtins/NAME.ts, ta_compile_call): every body is the library's, a body may
     * call a privileged intrinsic by its name, and none reads the global object (d-bc-builtins). */
    bool builtins;
    const ta_image_layout *layouts, *layout_buckets[64];
    /* Private cross-function specializations planned after linked facts: shared compact plans,
     * a dense per-source resolved-call index of plan IDs (0 = none), and the shared private
     * variant bodies. NULL until the planner creates a body or plan. */
    ta_specialization_plans *specializations;
    ta_buffer data;
    ta_buffer code;
    /* A write into code or data found no room: a LIMIT then names the image's buffer when it bounded
     * them (ta_compile_module), else the workspace. */
    bool output_full;
} ta_program;

typedef struct {
    ta_bytes name;
    uint32_t slot;
    uint8_t type;
    bool writable;
    bool cell;
    uint32_t declaration; /* One past a lexical declaration's start byte, or UINT32_MAX for var. */
    bool module;
    uint32_t flag;
    bool global; /* slot names an interned global object property. */
    bool session; /* slot names a realm slot: a session variable of the request. */
} ta_binding;

/* The ranges of slots a linked start function's modules hand on to the next (ta_body). */
enum { TA_MODULE_SPARE_RANGES = 8 };

/* The Backend A bytecode of a function written as several trees (src/emit-bc.c). */
typedef struct ta_bc_series ta_bc_series;

typedef struct {
    ta_function *function;
    const ta_function *generic_source; /* A generic entry's function (ta_build_dispatch): whose body it compiles. */
    uint32_t owner;
    ta_lexical *lexical;
    uint32_t temporary_slots[4]; /* One-based scratch slots for Number and managed references. */
    uint32_t argument_slot_count;
    /* A linked program's start function lowers its modules' top levels one after another: the frame
     * slots the modules before took, free once they ran, which the next module's lowering starts with,
     * as ranges [first, end) of slots, a module's joined to the one before when they meet (they do
     * unless code between them took slots); past TA_MODULE_SPARE_RANGES the latest replaces the last. */
    struct { uint32_t first, end; } module_spare[TA_MODULE_SPARE_RANGES];
    uint32_t module_spare_count;
    bool original_intrinsics, effectful;
    bool library;
    uint32_t generator; /* One-based: the generator object's local, then a value's and a resume kind's. */
    ta_bytes initializing;
    const ta_place *place; /* While ta_compile_body runs: the source its throw sites are in (ta_mark_token). */
    ta_bc_series *bc_series; /* While its trees are written one after another (a module's start): their bytecode so far. */
    ta_frame_live *frame_live; /* Pending whole-body WebAssembly facts; NULL after another piece. */
    const ta_continuation_piece *pieces; /* Suspending WebAssembly pieces, in reverse emission order. */
    uint32_t wasm_ordinal; /* Next physical instruction, or selected continuation leaf, across all pieces. */
    const ta_root_selection *roots; /* Immutable pending ordinary selection, across pieces and marks. */
    ta_program *program;
    ta_writer writer;
} ta_body;

/* Where code is emitted: the place its diagnostics point at and the body being written. */
typedef struct { ta_place *place; ta_body *body; } ta_emitter;
/* A literal to intern, and where its decoded UTF-16 units go (NULL: not wanted). */
typedef struct { ta_literal literal; ta_bytes *decoded_units; } ta_string_request;

/* A fallback whose left operand is known to exist is checked by the
 * compiler, then all contributions from the fallback are discarded. */
typedef struct {
    const ta_image_layout *layouts;
    size_t arena_used;
    size_t code_length;
    size_t data_length;
    ta_call_site *calls;
    ta_position_site *positions;
    ta_bc_position_site *bc_positions;
    ta_value_use *value_uses;
    ta_bytes code, bc_code;
    ta_frame_live *frame_live;
    const ta_continuation_piece *pieces;
    const ta_frame_live *frame_liveness;
    uint32_t wasm_ordinal;
    const ta_root_selection *roots;
    const ta_root_body *root_bodies;
    uint32_t wasm_undefined_global;
    uint32_t intrinsic_count;
    uint8_t code_needs;
    uint32_t local_count;
    uint32_t temporary_slots[4];
    uint32_t argument_slot_count;
    bool input_memory;
    bool export_memory;
    bool effectful;
} ta_emission_mark;

enum { TA_FRAME_TARGET = 1, TA_FRAME_SUPER_CALL = 2, TA_FRAME_SUPER_PROPERTY = 4 };

extern const uint8_t ta_host_source[];
extern const uint8_t ta_compiler_source[];



/* place.c: diagnostics at a byte of a source, and reading its tree. */
/* A construct outside the supported profile, or a limit: TA_TINYSCRIPT_UNSUPPORTED. */
bool ta_error(const ta_place *place, const char *message);

/* A re-export of a CommonJS module (module.exports = require(specifier)), asked of the importer: the
 * specifier as written and where; answered with the named exports of the module it names when that
 * is CommonJS too (commonjs set), which the re-exporting module declares as its own. */
typedef struct {
    ta_bytes specifier;
    uint32_t offset;
    const ta_bytes *names;
    uint32_t name_count;
    bool commonjs;
    uint32_t target; /* The source the specifier names, UINT32_MAX for none. */
} ta_commonjs_reexport;
/* A source read for an import, and how to ask whether its package's type is "module" (asked only of a
 * .js source that looks CommonJS) and what a re-export names. */
typedef struct {
    ta_bytes name, text;
    uint32_t index;
    bool (*module_type)(void *context, uint32_t index);
    /* Fills reexport; false when the compilation failed. */
    bool (*reexport)(void *context, uint32_t index, ta_commonjs_reexport *reexport);
    void *context;
} ta_commonjs_source;
/* The text to compile: the source's own, or, for a CommonJS module, its wrapper's, the original
 * shift bytes in, and the named exports the wrapper declares (commonjs.c, d-commonjs-interop). */
typedef struct {
    ta_bytes text;
    uint32_t shift;
    bool commonjs;
    const ta_bytes *names;
    uint32_t name_count;
} ta_commonjs_result;
bool ta_commonjs_wrap(ta_compilation *compilation, const ta_commonjs_source *source, ta_commonjs_result *result);
/* A source of the request's own, wrapped when it is a CommonJS module (imports.c); a Script never is. */
bool ta_commonjs_supplied(ta_compilation *compilation, ta_program *program, uint32_t index);
/* Adds the evaluate helper (program->evaluate_helper) to the program's modules, once. */
bool ta_evaluate_helper(ta_compilation *compilation, ta_program *program);
/* An early error ECMA-262 defines (a SyntaxError before evaluation): TA_TINYSCRIPT_INVALID. */
bool ta_early_error(const ta_place *place, const char *message);
/* A limit of the compiler's, as deep nesting meets one: TA_TINYSCRIPT_LIMIT. */
bool ta_limit(const ta_place *place, const char *message);
/* The place at byte offset of the tree's source. */
ta_place ta_tree_place(ta_compilation *compilation, const ta_source_tree *tree, uint32_t offset);
/* A node of a source's tree, held by value. */
typedef struct { const ta_syntax *syntax; tinyparse_tree_cursor_storage storage; } ta_syntax_node;
uint32_t ta_node_start(const ta_syntax_node *node);
uint32_t ta_node_end(const ta_syntax_node *node);
/* Whether a formal parameter is TypeScript's this parameter (f(this: Node)), which is erased. */
bool ta_this_parameter(const ta_syntax_node *parameter);
ta_grammar_symbol ta_node_symbol(const ta_syntax_node *node);
ta_bytes ta_node_text(const ta_source_tree *tree, const ta_syntax_node *node);
/* The node's child under field, or its first or next named child (one that is not a token or trivia):
 * false for none. */
bool ta_node_field(ta_syntax_node *node, ta_grammar_field field);
bool ta_node_first(ta_syntax_node *node);
bool ta_node_next(ta_syntax_node *node);
bool ta_trivia_symbol(ta_grammar_symbol symbol);
/* A node sought in a tree: where it starts and its symbol, and a node near it to search from (NULL:
 * the root). */
typedef struct { uint32_t offset; ta_grammar_symbol symbol; const ta_syntax_node *near; } ta_node_sought;
/* The innermost node of the tree that starts at the offset and has the symbol: false for none. From a
 * near node, only the subtree of its lowest ancestor that starts before the offset and holds it is
 * searched, which holds every such node: a search costs the depth and width near it, not the root's. */
bool ta_node_at(const ta_syntax *syntax, ta_node_sought sought, ta_syntax_node *node);
/* A walk of a node's subtree in document order, trivia included, the node itself first. */
typedef struct { ta_syntax_node node; uint32_t root_depth; bool started; } ta_node_walk;
void ta_walk_begin(ta_node_walk *walk, const ta_syntax_node *root);
/* Moves to the next node, not into the current one's children when skip: false at the end. */
bool ta_walk_next(ta_node_walk *walk, bool skip);
/* A name a binding may not take in strict code (ECMA-262 13.1.1). */
bool ta_reserved_binding(ta_bytes name);
const ta_ts_declaration *ta_type_name_lookup(const ta_source_facts *source, ta_bytes name, uint32_t offset);
/* A source's imported field summary for a type-only binding name. */
const ta_ts_summary *ta_imported_type_summary(const ta_source_facts *source, ta_bytes name);
/* The representation an annotation naming a TypeScript enum takes (lower-tree-enum.c): TA_NUMBER
 * when every member of the enum declared around offset is a number constant, TA_STRING when every
 * one is a string constant; 0 when the name is no such enum. */
uint8_t ta_enum_annotation(const ta_source_facts *facts, ta_bytes name, uint32_t offset);

/* hints.c: types from TypeScript annotations, and function signatures. */
/* The representation the annotation node gives (a type_annotation or return_type_annotation); a type
 * the hints do not read is dynamic. arguments, when not NULL, is set for a string[] (main's). */
typedef struct { const ta_source_tree *tree; const ta_syntax_node *annotation; bool *arguments; } ta_annotation_request;
uint8_t ta_annotation(ta_compilation *compilation, const ta_annotation_request *request);
/* A function's signature read from its node: name, parameters, their types and forms, its result
 * type, body and end. */
typedef struct {
    ta_compilation *compilation;
    const ta_source_tree *tree;
    const ta_syntax_node *node;
    uint32_t owner; /* Function index in program->functions, or one-based closure id when closure is set. */
    uint32_t function; /* Resolved function index in this source's resolved table, or TA_RESOLVE_NONE. */
    bool closure;
} ta_signature_request;
bool ta_signature(const ta_signature_request *request, ta_function *function);
/* A nested function's signature: parameters dynamic unless annotated, its form's flags. */
bool ta_closure_signature(const ta_signature_request *request, ta_lexical *fn);

/* imports.c */
void ta_include_module(ta_program *program, uint32_t source);
/* Tables that grow in the compilation's arena: a new block from its top,
 * which a restored emission never takes back (ta_grow_table). The reserve
 * functions make room for count entries; false when the arena is spent. */
void *ta_grow_table(ta_arena *arena, ta_bytes old, size_t bytes);
/* Takes back the interned literals whose records lie past data_length (a restored emission's). */
void ta_drop_literals_after(ta_program *program, size_t data_length);
/* Makes or grows the literal table before a lowering takes the arena's top (literal.c). */
void ta_reserve_literals(ta_program *program, uint32_t source_bytes);
/* bytes from the arena's top, 8-aligned and not cleared, for stacks that write each entry before
 * reading it; NULL when the arena is spent. */
void *ta_take_top(ta_arena *arena, size_t bytes);
bool ta_reserve_functions(ta_program *program, uint32_t count);
bool ta_reserve_imports(ta_program *program, uint32_t count);
bool ta_reserve_closures(ta_program *program, uint32_t count);
bool ta_reserve_sources(ta_compilation *compilation, ta_program *program, uint32_t count);
/* A module's statement read from its node: the tree, the program and the statement. */
/* offset: the statement's start, where a refusal without a node of its own points. */
typedef struct { ta_compilation *compilation; const ta_source_tree *tree; ta_program *program; uint32_t offset; } ta_module_reader;
/* A module specifier as written, its quotes included, and where it is. */
typedef struct { ta_bytes quoted; uint32_t offset; } ta_specifier;
/* The source a specifier names (an import()'s when dynamic): its index, TA_SOURCE_MISSING, or
 * UINT32_MAX with a refusal reported (imports.c). */
uint32_t ta_import_path(const ta_module_reader *reader, ta_specifier specifier, bool dynamic);
bool ta_imports(const ta_module_reader *reader, const ta_syntax_node *statement);
/* An import() call: its module read with the program, and the import recorded (ta_dynamic_import). */
bool ta_read_dynamic_import(const ta_module_reader *reader, const ta_syntax_node *node);
/* A direct eval (eval called by its bare name): the code it compiles may run import(), so the program
 * gets what a computed import() needs (the helper, every module's namespace module, the candidates),
 * once. Code compiled at run time gets none: its import() calls its caller's importer. */
bool ta_read_direct_eval(const ta_module_reader *reader, const ta_syntax_node *node);
/* The decorators helper module, added the first time a decorator is read. */
bool ta_decorator_helper(const ta_module_reader *reader);
/* When an import() names a computed specifier: a namespace module for each module read so far that
 * has none, which the inventory reads with the other namespace modules. */
bool ta_computed_import_targets(ta_compilation *compilation, ta_program *program);
/* When an import() names a computed specifier: every module source of the request the program has
 * not read yet (a host's candidates: the entry's siblings, test262's fixtures), to be read too. */
void ta_computed_import_candidates(ta_compilation *compilation, ta_program *program);
/* Whether the start (the entry, the scripts) or their static imports reach source: the start links and evaluates it. */
bool ta_statically_reached(const ta_program *program, const ta_tinyscript_compile_request *request, uint32_t source);
/* An export statement: handled is set when it was all of the statement (no declaration follows). */
bool ta_exports(const ta_module_reader *reader, const ta_syntax_node *statement, bool *handled);
bool ta_add_export(const ta_module_reader *reader, ta_export_entry entry);
/* The type an export of a TypeScript declaration names (interface, type, declare, an overload). */
bool ta_exported_type(const ta_module_reader *reader, const ta_syntax_node *declaration);
ta_resolution ta_resolve_export(const ta_program *program, uint32_t source, ta_bytes name);
ta_resolution ta_resolve_import(const ta_program *program, const ta_import *item);
void ta_link_member_calls(const ta_compilation *compilation, const ta_program *program);
bool ta_link_exports(ta_place *place, ta_program *program);
/* Attach imported interface summaries to importing sources through the existing import edges. */
bool ta_link_type_summaries(ta_program *program);
bool ta_namespace_text(ta_compilation *compilation, ta_program *program, uint32_t module);
uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name);
const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name);
extern const ta_bytes ta_template_site_name;
extern const ta_bytes ta_import_meta_name;
bool ta_add_module_step(const ta_module_reader *reader, ta_module_step step);
void ta_append_binding(ta_program *program, ta_module_binding *binding);
/* A module declaration's kind: const or not, exported, and var (hoisted). */
typedef struct { bool writable, exported, hoisted; } ta_declaration_flags;
bool ta_module_declaration(const ta_module_reader *reader, const ta_syntax_node *declaration, ta_declaration_flags flags);
bool ta_hoist_module_vars(const ta_module_reader *reader, const ta_syntax_node *statement);

/* binding.c */
bool ta_inventory(ta_compilation *compilation, ta_program *program,
                         ta_tinyscript_compiler *scanner);
bool ta_inventory_closures(ta_compilation *compilation, ta_program *program);
/* Where a closure is made: the start byte of its node (a method's parameters) in a source, and its
 * owner (UINT32_MAX: any). */
typedef struct { uint32_t source, offset, owner; } ta_closure_site;
/* The one-based closure made there: 0 for none. */
uint32_t ta_closure_made_at(const ta_program *program, const ta_closure_site *site);
/* Marks each stable captured callee (ta_resolve_stable_callee) of the source that is neither a
 * generator nor async with the one closure the program makes for its declaration
 * (ta_resolved_binding.closure; 0 for every other binding, and for a declaration with two
 * closures). Every invocation of the function around it makes one instance of that closure,
 * which its binding holds from then on: a call of the binding can enter the closure's generic
 * entry directly, with the value the binding holds as its callee (TA_CALL_CLOSURE). Called by
 * ta_inventory_closures for the program's code (not code compiled at run time, not the
 * built-ins'), once closures have their final owners. */
void ta_stable_closures(const ta_program *program, const ta_source_facts *facts);
/* A class's plan: its fields (with their initializer closures) and its constructor's closure, the
 * explicit one's or a default one's. */
typedef struct ta_class_plan {
    struct ta_class_plan *next;
    uint32_t source, start;
    ta_class_field *fields;
    uint32_t constructor, default_constructor; /* One-based closures, 0 for none. */
} ta_class_plan;
const ta_class_plan *ta_class_at(const ta_program *program, uint32_t source, uint32_t offset);
uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name);
/* The import binding of source named name, or NULL. */
const ta_import *ta_import_named(const ta_program *program, uint32_t source, ta_bytes name);
/* The rebound definition a resolved binding's lifted arrow or function expression made
 * (ta_module_lifted), or UINT32_MAX. */
uint32_t ta_lifted_definition(const ta_program *program, uint32_t source, const ta_resolved_binding *binding);
/* The definition a resolved export or import proves for good: an exported function declaration,
 * or a lifted definition reached through stable aliases and imports. A const whose value is a
 * factory call is stable but not callable proof; a written or rebound name, a class, a var, a
 * mutable binding a direct eval can write, and a cycle have none either. UINT32_MAX for none. */
uint32_t ta_export_definition(const ta_program *program, ta_resolution resolved);
/* WebAssembly encoding, linking and instruction ordinals (ir-wasm.c). */
bool ta_wasm_body_finish(ta_body *body);
/* A short workspace or code buffer can be retried; format limits and unresolved targets cannot. */
typedef enum {
    TA_WASM_LINKED, TA_WASM_LINK_FULL, TA_WASM_LINK_TARGET_LIMIT, TA_WASM_LINK_INVALID
} ta_wasm_link_outcome;
ta_wasm_link_outcome ta_wasm_link(ta_program *program);
void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index);
void ta_integer(ta_writer *writer, uint32_t number);
bool ta_intrinsic_call(ta_body *body, uint32_t intrinsic);
/* False when the workspace has no room for the call site: the body's writer is left as it was. */
bool ta_definition_call(ta_body *body, uint32_t function, bool tail);
/* The instruction emitted next is a throw site, at byte offset of the body's source. False when the
 * workspace has no room for the site. */
bool ta_mark_token(ta_body *body, uint32_t offset);
/* Whether the body's code is all written. Only a write that found the code full fails its writer;
 * the program remembers it (output_full). */
bool ta_body_written(ta_body *body);
/* Whether the selected backend has produced a function body. */
bool ta_function_written(const ta_function *function);
/* A method may enter a plain function without passing its receiver only with this proof. */
bool ta_call_receiver_independent(const ta_program *program, uint32_t definition);
ta_emission_mark ta_mark_emission(const ta_body *body);
void ta_restore_emission(ta_body *body, const ta_emission_mark *mark);


/* literal.c */
bool ta_intern_string(ta_emitter at, ta_string_request request, uint32_t *offset);
bool ta_regex_literal(ta_bytes literal, ta_regex_request *request);
ta_compiled_pattern *ta_pattern_at(const ta_program *program, ta_regex_request request);
bool ta_collect_regexes(ta_compilation *compilation, ta_program *program);
bool ta_regex_dfa_fits(ta_arena *scratch, ta_bytes text);
const ta_resolved_source *ta_tree_resolved(const struct ta_tree_facts *facts);
/* Per resolved function, the retained result annotation table, allocated on first use. */
ta_ts_annotation **ta_tree_function_results(struct ta_tree_facts *facts, uint32_t count, ta_arena *arena);
const ta_ts_annotation *ta_tree_function_result(const struct ta_tree_facts *facts, uint32_t function, uint32_t count);
bool ta_collect_namespaces(ta_compilation *compilation, ta_program *program);
bool ta_emit_namespaces(ta_program *program);
bool ta_plain_parameters(const ta_function *function);
uint32_t ta_parameter_length(const ta_function *function);
uint32_t ta_module_steps(const ta_program *program);
/* Whether a source is a Script (its top level a global environment), not a module. */
bool ta_script_source(const ta_program *program, uint32_t source);
ta_function *ta_generic_entry(ta_program *program, uint32_t parameters);
bool ta_describe_callable(ta_emitter at, const ta_function *source, ta_function *entry);
/* A new local of the function's frame, of the given type: its slot, or UINT32_MAX past TA_MAX_LOCALS
 * or past the arena. */
uint32_t ta_frame_local(ta_arena *arena, ta_function *fn, uint8_t type);
/* Appends a local of the given type to the function; false past TA_MAX_LOCALS or the arena. */
bool ta_append_local_type(ta_arena *arena, ta_function *fn, uint8_t type);
/* protocol.c */
/* A name as the source uses it: after a dot or not. */
bool ta_build_descriptor_driver(ta_program *program);
bool ta_build_own_value_driver(ta_program *program);
bool ta_build_iterable_driver(ta_program *program);
bool ta_build_coercion_driver(ta_compilation *compilation, ta_program *program);
struct ta_tree_unit;
/* Source-only fixed point, before any function emits code. ta_function.summary exposes
 * scalar and escape facts, never declared contracts. A budget opt-out leaves it NULL. */
bool ta_analyze_functions(const struct ta_tree_unit *unit, ta_program *program);
/* The generic entries: each addressed definition's, lowered from the tree when it covers one
 * (lower-tree.h), else by the token compiler. */
bool ta_build_dispatch(ta_compilation *compilation, const struct ta_tree_unit *unit, ta_program *program);
bool ta_build_compact_dispatch(ta_program *program);
/* WebAssembly's closure adapters, one for each count a TA_CALL_ADAPTER call site names. */
bool ta_build_closure_adapters(ta_program *program);
/* lower-tree.h: compiles the function from its tree when it covers it (also declared there). */
bool ta_tree_function(const struct ta_tree_unit *unit, ta_place *place, ta_body *body);

bool ta_bitwise_operator(uint8_t opcode);

ta_binding *ta_session_binding(const ta_place *place, ta_bytes name, ta_binding *location);

const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name);

bool ta_logical_opcode(uint8_t opcode);

bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name);

/* Gives the definition an entry in the function table (its generic entry); false for one with no
 * address. Records that the physical body owner took it as a value. */
bool ta_address_definition(const ta_body *body, uint32_t definition);
bool ta_address_namespace(const ta_body *body, ta_namespace_plan *plan);
/* Call analysis includes potential namespaces. After lowering, their creators own the value edges. */
bool *ta_export_surfaces(const ta_compilation *compilation, const ta_program *program, bool include_namespaces);
/* After every body is lowered and validated, keeps only the functions reachable from observable
 * roots and function-value uses, remapping the image's function indices. */
bool ta_prune_functions(ta_compilation *compilation, ta_program *program);
void ta_patch_call(ta_program *program, ta_call_site *call, uint32_t target);

#endif
