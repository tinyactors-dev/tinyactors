#ifndef TA_TINYSCRIPT_INTERNAL_H
#define TA_TINYSCRIPT_INTERNAL_H

#include "tinyscript.h"
#include <stdbool.h>

typedef ta_tinyscript_bytes ta_bytes;
typedef ta_tinyscript_buffer ta_buffer;

/* Standard prefixed WebAssembly operations, separate from the generated single-byte table.
 * The inspection decoder accepts only these bulk-memory suboperations and memory zero. */
enum { TA_OP_BULK_MEMORY = 0xfc, TA_MEMORY_COPY = 10, TA_MEMORY_FILL = 11 };

/* The embedding API's nouns by the names the engine's own code gives them: a program prepared from
 * an image is a module, the engine an executor, a session an invocation, a step an outcome. */
typedef ta_tinyscript_program ta_tinyscript_module;
typedef ta_tinyscript_engine ta_tinyscript_executor;
typedef ta_tinyscript_session ta_tinyscript_invocation;
typedef ta_tinyscript_step ta_tinyscript_outcome;

/* A raw WebAssembly i64 lane as a value, eight little-endian bytes: what a module without
 * tinyscript's export ABI takes and returns. Not a JavaScript value, so not in the public value
 * table; the engine's tools and tests use it. */
enum { TA_TINYSCRIPT_I64_VALUE = TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE + 1 };

/* A prepare (wasm.c), which ta_tinyscript_program_open and the linked cache make. */
typedef struct {
    ta_bytes image;     /* Borrowed by the prepared module. */
    ta_buffer workspace; /* Retained by the prepared module. */
} ta_tinyscript_prepare_request;
typedef struct {
    ta_tinyscript_module *module;
    ta_tinyscript_diagnostic diagnostic;
} ta_tinyscript_prepare_result;

/* A bump arena. A session heap's main arena has a spill: an allocation that does not fit takes an
 * overflow block from the host allocator there (realm.c); every other arena has none. */
typedef struct ta_arena_spill ta_arena_spill;
typedef struct { uint8_t *data; size_t capacity; size_t used; ta_arena_spill *spill; } ta_arena;
typedef struct { ta_buffer *output; bool failed; } ta_writer;

enum {
    TA_NUMBER = 0x7c,
    TA_F32 = 0x7d,
    TA_I64 = 0x7e,
    TA_BOOLEAN = 0x7f,
    TA_VOID = 0x40,
    TA_BREAK_LOOP = TA_TINYSCRIPT_THROW + 2, /* Cleanup kinds after NEXT, RETURN and THROW: a loop exit's, plus its index. */
    TA_BIGINT = 1, /* Source representation. Lowered to a WASM i32 handle. */
    TA_STRING = 3, /* UTF-16 image record or invocation-owned prefix. */
    TA_SET = 4, /* Invocation-owned identity. */
    TA_FUNCTION = 14, /* Image-local function table identity. */
    TA_ACCESSOR = 20, /* Private property storage, never a JS value. */
    TA_WEAK_REF = 17,
    TA_WEAK_MAP = 15,
    TA_WEAK_SET = 16,
    TA_NATIVE = 12, /* Realm built-in function identity. */
    TA_RECORD = 11, /* Ordinary object with an identity and prototype. */
    TA_SYMBOL = 10, /* Positive invocation handle or negative well-known ID. */
    TA_ITERATOR = 8,
    TA_ITER_RESULT = 9, /* Legacy tagged representation for ordinary iterator result records. */
    TA_ARRAY = 7, /* Invocation-owned identity. */
    TA_MAP = 6, /* Invocation-owned identity. */
    TA_DYNAMIC = 5, /* JavaScript value with a runtime type, carried in i64. */
    TA_NULL = 2, /* Known null, represented by i32 zero. */
    TA_REGEXP = 250, /* Method owner. RegExp instances carry the ordinary object value tag. */
    TA_GENERATOR = 251, /* Method owner. Generator objects carry the ordinary object value tag. */
    TA_PROMISE = 252, /* Method owner. Promises carry the ordinary object value tag. */
    TA_ASYNCGENERATOR = 253, /* Method owner. Async generator objects carry the ordinary object value tag. */
    TA_ASYNCITERATOR = 254, /* Method owner: %AsyncIteratorPrototype%'s @@asyncIterator. */
    TA_DATE = 255, /* Method owner. Dates carry the ordinary object value tag. Owners are 16 bits
                    * (ta_native_methods, d-wide-ids): the next owner takes 256. */
    TA_TYPEDARRAY = 256, /* Method owner of %TypedArray%.prototype's natives; Uint8Arrays carry the
                          * ordinary object value tag. */
    TA_DOMEXCEPTION = 257, /* Method owner of DOMException.prototype's getters (builtin-web.c). */
    TA_TEXTENCODER = 258, /* Method owners of TextEncoder.prototype's and TextDecoder.prototype's */
    TA_TEXTDECODER = 259, /* methods (builtin-encoding.c). */
    TA_ARRAYBUFFER = 260, /* Method owner of ArrayBuffer.prototype's methods (builtin-typedarray.c). */
    TA_DATAVIEW = 261, /* Method owner of DataView.prototype's methods (builtin-typedarray.c). */
    TA_ASYNCFUNCTION = 262, /* Owners of %AsyncFunction%, %GeneratorFunction% and */
    TA_GENERATORFUNCTION = 263, /* %AsyncGeneratorFunction% themselves (builtin-function.c): */
    TA_ASYNCGENERATORFUNCTION = 264, /* each is its prototype's constructor, never a global. */
    TA_FINALIZATIONREGISTRY = 265, /* Method owner of FinalizationRegistry.prototype's methods (builtin-collection.c). */
    TA_URL = 266, /* Method owners of URL.prototype's and URLSearchParams.prototype's methods */
    TA_URLSEARCHPARAMS = 267, /* (builtin-url.c). */
    TA_DISPOSABLESTACK = 268, /* Method owners of DisposableStack.prototype's and */
    TA_ASYNCDISPOSABLESTACK = 269, /* AsyncDisposableStack.prototype's methods (disposable.c). */
    TA_HEADERS = 270, /* Method owner of Headers.prototype's methods (builtin-fetch.c). */
    TA_ABORTCONTROLLER = 271, /* Method owners of AbortController.prototype's and */
    TA_ABORTSIGNAL = 272, /* AbortSignal.prototype's methods (builtin-abort.c). */
    TA_REQUEST = 273, /* Method owners of Request.prototype's and */
    TA_RESPONSE = 274, /* Response.prototype's methods (fetch.c). */
    TA_EVENTTARGET = 275, /* Method owners of EventTarget.prototype's and */
    TA_EVENT = 276, /* Event.prototype's methods (events.c). */
    TA_MESSAGEPORT = 277, /* Method owner of MessagePort.prototype's methods (events.c). */
    TA_SHADOWREALM = 278, /* Method owner of ShadowRealm.prototype's methods (shadow-realm.c). */
    TA_SHAREDARRAYBUFFER = 279, /* Method owner of SharedArrayBuffer.prototype's methods (builtin-typedarray.c). */
    TA_REGEXPSTRING = 21, /* Iterator source only: a RegExp String Iterator. */
    TA_NAMESPACE = 22, /* A module namespace object (d-namespace-object). */
    TA_PROXY = 23, /* A Proxy exotic object (d-proxy-slice): a handle naming its target and handler. */
    TA_FIRST_GUEST_SLOT = 6, /* Image table references are independent of built-in IDs. */
    /* A function's declared parameters. A call with a spread, apply or bind gets a frame of
     * TA_SPREAD_WIDTH lanes, its further arguments past the width (a frame is as wide as the widest
     * declared function, so only a program that declares one wider pays for it). 27 is the most an
     * image function's TA_MAX_PARAMETERS lanes can be and still fit a uint32_t mask of widths
     * (emit.c, ta_interpreted_widths). */
    TA_SOURCE_PARAMETERS = 27,
    TA_SPREAD_WIDTH = 16,
    TA_MAX_PARAMETERS = TA_SOURCE_PARAMETERS + 4, /* Receiver, callee, new.target and actual count. */
    TA_LITERAL_FIELDS = 32, /* Image layout ordinals and value lanes. */
    TA_COMPACT_ARITIES = 4, /* Private WASM dispatch entries for known counts zero through three. */
    /* A function's locals: as many as a frame of the executor's locals holds (TA_LOCAL_CHUNK). */
    TA_MAX_LOCALS = 4096,
    TA_INLINE_LOCAL_TYPES = 256, /* The types a function keeps inline (ta_function). */
    TA_MAX_OPERANDS = 256, /* A lowering's operands of one call or list: lanes, arguments, steps. */
    TA_PAGE_BYTES = 65536,
    TA_INPUT_ADDRESS = TA_PAGE_BYTES,
};
_Static_assert(TA_MAX_PARAMETERS < 32, "an image function's width is a bit of a uint32_t mask (emit.c)");

/* SESSION_READ's and SESSION_WRITE's operand (d-eval-module-bindings): a realm slot, or with
 * TA_SESSION_MODULE set a module binding of the program a direct eval's code names: its global's
 * index in TA_SESSION_GLOBAL, and one past its dead zone flag's global (0 for none) in TA_SESSION_FLAG.
 * docs/compiler.md describes it. */
static const uint32_t TA_SESSION_MODULE = UINT32_C(1) << 31;
static const uint32_t TA_SESSION_GLOBAL = (UINT32_C(1) << 15) - 1;
static const uint32_t TA_SESSION_FLAG_SHIFT = 15;
static const uint32_t TA_SESSION_FLAG = ((UINT32_C(1) << 16) - 1) << 15;

/* Small strings and single code points use references just above INT32_MIN.
 * The following range names immutable UTF-16 strings shared by all images. */
enum {
    TA_NAME_REFERENCE = INT32_MIN + 0x110001,
    TA_SYMBOL_NAME_REFERENCE = TA_NAME_REFERENCE + 256,
    TA_SYMBOL_MEMBER_REFERENCE = TA_SYMBOL_NAME_REFERENCE + 128,
    TA_NATIVE_NAME_REFERENCE = TA_SYMBOL_NAME_REFERENCE + 256,
    TA_NAME_UNDEFINED = 0, TA_NAME_OBJECT, TA_NAME_BOOLEAN, TA_NAME_NUMBER,
    TA_NAME_BIGINT, TA_NAME_STRING, TA_NAME_FUNCTION, TA_NAME_SYMBOL, TA_NAME_COUNT
};

typedef enum { TA_HINT_STRING, TA_HINT_NUMBER, TA_HINT_DEFAULT, TA_HINT_TEXT } ta_primitive_hint;

enum { TA_PROTO_NAME_REFERENCE = TA_NATIVE_NAME_REFERENCE + 65536, /* Native ids are 16 bits (d-native-block-globals). */
    TA_FIELD_LENGTH, TA_FIELD_NAME, TA_FIELD_VALUE, TA_FIELD_DONE, TA_FIELD_MESSAGE, TA_FIELD_CAUSE, TA_FIELD_GLOBAL_THIS, TA_FIELD_PROTOTYPE, TA_FIELD_CONSTRUCTOR, TA_FIELD_MATH, TA_FIELD_LAST_INDEX, TA_FIELD_REGEX_SOURCE, TA_FIELD_REGEX_FLAGS, TA_FIELD_EMPTY_REGEX, TA_FIELD_WRITABLE, TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE, TA_FIELD_GET, TA_FIELD_SET, TA_FIELD_ERROR, TA_FIELD_SUPPRESSED, TA_FIELD_ERRORS, TA_FIELD_NEXT, TA_FIELD_CALLEE, TA_FIELD_INDEX, TA_FIELD_INPUT, TA_FIELD_GROUPS, TA_FIELD_INDICES, TA_FIELD_JSON, TA_FIELD_REFLECT, TA_FIELD_CONSOLE, TA_FIELD_MODULE, TA_FIELD_PERFORMANCE, TA_FIELD_PERFORMANCE_TAG, TA_FIELD_TIME_ORIGIN, TA_ERROR_NAME_REFERENCE };

/* The other own-value modes are intrinsic ids for values, entries and spread. */
enum { TA_VISIT_DEFINE = 0, TA_VISIT_ASSIGN_SOURCES, TA_VISIT_ASSIGN_KEYS };
enum { TA_DEFINE_THROW, TA_DEFINE_REFLECT, TA_DEFINE_STAGE };
enum { TA_DESC_ENUMERABLE, TA_DESC_CONFIGURABLE, TA_DESC_VALUE, TA_DESC_WRITABLE, TA_DESC_GET, TA_DESC_SET, TA_DESC_COUNT };

/* The mode accompanying the first argument of the object_box import. */
enum { TA_BOX_TO_OBJECT, TA_BOX_NEW_NUMBER, TA_BOX_NEW_BIGINT, TA_BOX_NEW_STRING, TA_BOX_NEW_BOOLEAN };

/* Encoded operands of the script environment import. Each script checks all
 * of its declarations before installing its first binding. */
enum { TA_ENV_READ, TA_ENV_OPTIONAL, TA_ENV_PRESENT, TA_ENV_CHECK_VAR, TA_ENV_CHECK_FUNCTION,
       TA_ENV_CHECK_LET, TA_ENV_CHECK_CONST, TA_ENV_CREATE_VAR, TA_ENV_CREATE_FUNCTION,
       TA_ENV_CREATE_LET, TA_ENV_CREATE_CONST };

/* A for-of cursor while the protocol's next, done or value runs and while its body runs. */
enum { TA_TREE_OF_STEPPING = -1, TA_TREE_OF_INSIDE = -2 };

/* TA_ITER_PROTOCOL: the built-in iterator of a string, an array, a collection or an iterator,
 * else handle 0, which a for-of hands to the iteration protocol; ITER_STEP on 0, -1 or -2 ends.
 * TA_ITER_ARRAY_CHECK: the array a checked annotation promises (a non-array traps), true when its
 * iteration is the native one. */
enum { TA_ITER_DEFAULT, TA_ITER_KEYS, TA_ITER_VALUES, TA_ITER_ENTRIES, TA_ITER_OPTIONAL, TA_ITER_PROTOCOL, TA_ITER_FOR_OF, TA_ITER_CLOSE_CHECK, TA_ITER_ARRAY_CHECK };
/* What a generated import() body is (ta_function.evaluator): none, a module's evaluator, or the refusal that traps. */
enum { TA_EVALUATOR_NONE, TA_EVALUATOR_MODULE, TA_EVALUATOR_REFUSAL, TA_EVALUATOR_MISSING, TA_EVALUATOR_READY };

unsigned ta_type_name(uint8_t kind);
ta_bytes ta_type_name_units(unsigned index);

static inline bool ta_weak_collection_type(uint8_t kind)
{
    return kind == TA_WEAK_MAP || kind == TA_WEAK_SET;
}

/* A Map, a Set, a WeakMap, a WeakSet or a WeakRef: an object whose own properties live in a
 * record beside it (ta_collection_properties). */
static inline bool ta_side_properties_type(uint8_t kind)
{
    return kind == TA_MAP || kind == TA_SET || kind == TA_WEAK_MAP || kind == TA_WEAK_SET || kind == TA_WEAK_REF;
}

static inline bool ta_collection_type(uint8_t kind)
{
    return kind == TA_SET || kind == TA_MAP;
}

static inline bool ta_object_type(uint8_t kind)
{
    return kind == TA_WEAK_REF || kind == TA_FUNCTION || kind == TA_NATIVE || kind == TA_RECORD || kind == TA_ARRAY || kind == TA_ITERATOR || kind == TA_ITER_RESULT || kind == TA_NAMESPACE || kind == TA_PROXY || ta_collection_type(kind) || ta_weak_collection_type(kind);
}

static inline uint8_t ta_wasm_type(uint8_t type)
{
    if (type == TA_DYNAMIC) return TA_I64;
    return type == TA_SYMBOL || type == TA_BIGINT || type == TA_NULL || type == TA_STRING || ta_object_type(type) ? TA_BOOLEAN : type;
}

/* Source-only TypeScript spans from the generated parse tree. */
enum { TA_TS_NONE, TA_TS_DECLARATION, TA_TS_OBJECT, TA_TS_FIELD, TA_TS_OTHER_MEMBER, TA_LITERAL_LAYOUT, TA_LITERAL_MEMBER, TA_TS_PARAMETERS, TA_TS_PARAMETER, TA_TS_ARGUMENTS, TA_TS_HERITAGE, TA_TS_ANNOTATION };


enum { TA_FIELD_INSTANCE = 1, TA_FIELD_STATIC, TA_FIELD_BLOCK };
/* What a private name names (a private name is a ta_symbol at run time, builtin.h). */
enum { TA_PRIVATE_NONE, TA_PRIVATE_FIELD, TA_PRIVATE_METHOD, TA_PRIVATE_ACCESSOR, TA_PRIVATE_BRAND };

enum { TA_HAS_CATCH = 1, TA_HAS_FINALLY = 2 };

enum { TA_LEXICAL_NONE, TA_LEXICAL_LET, TA_LEXICAL_CONST };

/* class_method accepts raw constructor or literal record handles at its
 * boundary. Existing images use zero/one for an ordinary instance/static method. */
enum { TA_METHOD_STATIC = 1, TA_METHOD_GET = 2, TA_METHOD_SET = 4, TA_METHOD_LITERAL = 8 };
enum { TA_FORM_NONE, TA_FORM_FUNCTION, TA_FORM_ARROW, TA_FORM_DECLARATION, TA_FORM_METHOD, TA_FORM_CLASS_CTOR, TA_FORM_DERIVED_CTOR };

enum { TA_WORD, TA_LITERAL_NUMBER, TA_LITERAL_STRING, TA_LITERAL_REGEX, TA_TEMPLATE_CHUNK, TA_TEMPLATE_RAW };

/* A function compiled at run time (d-linked-images): where its wrapper put the parameters' parentheses
 * and the body's braces, as byte offsets in source 0. Its parameters and body are each valid alone
 * (CreateDynamicFunction, 20.2.1.1.1) when the parse of the whole has the function's
 * formal_parameters and statement_block at exactly these. All zero: not such a compilation. */
/* planned_global's index for a direct eval (eval called by its name), refused where it runs until it
 * keeps its caller's variables in environment records (p2-dynamic-code); the others name ta_planned_globals. */
enum { TA_PLANNED_DIRECT_EVAL = 65535 };

/* The frame names a direct eval's code reaches in its caller as an arrow does in its function, in the
 * order of an arrow's captures of them (lower-tree-function.c). class.initializer, whose cell nothing
 * reads, says the caller is a field's initializer, where the code naming arguments is an early error
 * (19.2.1.1 PerformEval, step 7). */
enum { TA_EVAL_FRAME_THIS, TA_EVAL_FRAME_NEW_TARGET, TA_EVAL_FRAME_ARGUMENTS, TA_EVAL_FRAME_SUPER_HOME,
       TA_EVAL_FRAME_SUPER_CALLEE, TA_EVAL_FRAME_CLASS_FIELDS, TA_EVAL_FRAME_INITIALIZER, TA_EVAL_FRAME_NAMES };
static const char *const ta_eval_frame_names[TA_EVAL_FRAME_NAMES] = {"this", "new.target", "arguments", "super.home",
    "super.callee", "class.fields", "class.initializer"};

/* The refusals a compile at run time reports by their own reason: the compiler's message, matched by
 * its text before the compile's scratch is released (linked.c); any other refusal is reported as
 * the generic "the source uses what compiling at run time does not support". */
static const char *const ta_linked_refusals[] = {"super() in eval code of a constructor whose class has instance fields or parameter properties"};
enum { TA_LINKED_REFUSALS = sizeof ta_linked_refusals / sizeof *ta_linked_refusals };

/* A module binding a direct eval's code names (d-eval-module-bindings): a dynamic value read and
 * written through SESSION_READ and SESSION_WRITE with operand (TA_SESSION_MODULE), read-only or not. */
typedef struct {
    ta_bytes name;
    uint32_t operand;
    bool read_only;
} ta_eval_module_binding;

typedef struct {
    uint32_t function_start, parameters_open, parameters_close, body_open, body_close;
    bool eval; /* The function is eval code (PerformEval, 19.2.1.1): its value is the completion value. */
    bool direct; /* A direct eval's code: the caller's bindings are its closure's (linked.c, ta_direct_eval). */
    bool sloppy_this; /* Made by Function or its kin (CreateDynamicFunction): this binds as non-strict (d-function-this). */
    const ta_eval_module_binding *module_bindings; /* A direct eval's: the caller's module bindings it may name. */
    uint32_t module_binding_count;
    /* A direct eval's: one past the records' line of each frame name its caller passed ('f'), 0 for
     * none, in ta_eval_frame_names' order. */
    uint32_t frame_records[TA_EVAL_FRAME_NAMES];
    /* A Script compiled at run time whose entry returns its completion value (ScriptEvaluation, 16.1.6),
     * which a guest realm's evalScript and ShadowRealm's evaluate take. */
    bool script_completes;
    /* ShadowRealm's evaluate: the Script's top-level let, const and class bind in an environment of
     * the evaluation's own, not the realm's (PerformShadowRealmEval, GetShadowRealmContext). */
    bool evaluation;
    /* ShadowRealm's importValue: a module compiled as a Script entry of its own, its code module code,
     * every top-level binding its entry's (resolve.c), and the entry's value a record of its exports'
     * values when it ends. */
    bool module_instance;
} ta_wrapped_function;

/* A source whose text the compiler wrapped (a CommonJS module's, d-commonjs-interop): its
 * diagnostics and positions point into the original, shift bytes earlier. */
typedef struct ta_source_shift {
    struct ta_source_shift *next;
    uint32_t source, shift;
    /* The named exports its wrapper declares (commonjs.c), which a module that re-exports it
     * (module.exports = require(...)) declares too; NULL while it is being wrapped. */
    const ta_bytes *names;
    uint32_t name_count;
} ta_source_shift;

/* A file a compile looked up by name (d-compile-rounds): its text, missing, or asked of the host
 * and not answered yet. */
enum { TA_LOOKUP_FOUND, TA_LOOKUP_MISSING, TA_LOOKUP_ASKED };
typedef struct { ta_bytes name, text; uint8_t state; } ta_lookup_entry;

/* The answers a resumable compile has (discovery.c). While discovery records, a name the table does
 * not hold is added as asked and the lookup is blocked: it answers "missing" to its caller, and
 * blocked tells discovery to take nothing from that resolution. */
typedef struct {
    ta_lookup_entry *entries;
    uint32_t count, capacity;
    ta_arena *arena; /* Where new entries and their names go. */
    bool recording;
    bool blocked;
    bool full; /* An asked name found no room: discovery cannot go on. */
    uint32_t strays; /* Names a compile over the table asked that discovery never did. */
} ta_lookup_table;

struct ta_tree_trees;
struct ta_cjs_frame;

typedef struct {
    const ta_tinyscript_compile_request *request;
    struct ta_tree_trees *trees; /* The parsed trees a scan keeps for lowering (lower-tree.h). */
    ta_tinyscript_source *sources;
    ta_source_shift *shifts;
    struct ta_cjs_frame *commonjs_frames; /* The CommonJS sources being wrapped, innermost first (commonjs.c). */
    ta_lookup_table *lookup; /* A resumable compile's answers, or NULL. */
    uint32_t source_count, supplied_arguments;
    ta_tinyscript_diagnostic *diagnostic;
    ta_arena arena;
    ta_tinyscript_status status;
    ta_wrapped_function wrapped;
} ta_compilation;

/* A TypeScript interface's fields, an alias to a named type, a scalar, a collection (array,
 * set, map, ...), an alias application whose target summary waits for module linking, a
 * reference to an enclosing alias's type parameter, or a function type's result contract, in
 * source-owned bytes: the summary is made while the declaring tree is alive, so an importer
 * never retains a tree node. */
enum { TA_TS_SUMMARY_NONE, TA_TS_SUMMARY_FIELDS, TA_TS_SUMMARY_ALIAS, TA_TS_SUMMARY_SCALAR,
       TA_TS_SUMMARY_COLLECTION, TA_TS_SUMMARY_APPLICATION, TA_TS_SUMMARY_PARAMETER,
       TA_TS_SUMMARY_FUNCTION };
/* Outermost Partial/Required wrapper an APPLICATION summary carries until linked. */
enum { TA_TS_WRAPPER_NONE = 0, TA_TS_WRAPPER_OPTIONAL = 1, TA_TS_WRAPPER_REQUIRED = 2 };
typedef struct {
    ta_bytes name;
    ta_bytes alias; /* A scalar alias name retained until loaded modules are linked. */
    uint8_t type; /* TA_NUMBER, TA_BOOLEAN, TA_STRING or 0 when the field is not a scalar. */
    uint8_t parameter; /* One past the type parameter ordinal, or 0 when the field is not one. */
    bool optional;
} ta_ts_field;
typedef struct ta_ts_summary {
    ta_ts_field *fields;
    ta_bytes alias; /* ALIAS: target type name; COLLECTION: element type name until linked;
                     * APPLICATION: the applied alias name. */
    struct ta_ts_summary *element; /* COLLECTION: the resolved element summary;
                                    * FUNCTION: the resolved result summary. */
    struct ta_ts_summary *arguments[2]; /* APPLICATION: retained argument summaries. */
    uint8_t count, kind;
    uint8_t collection; /* TA_TS_SUMMARY_COLLECTION: TA_ARRAY, TA_SET, TA_MAP, ... */
    uint8_t type; /* TA_TS_SUMMARY_SCALAR: TA_NUMBER, TA_BOOLEAN or TA_STRING. */
    uint8_t parameter; /* One past the type parameter ordinal for an alias's target, a collection's
                        * element or a parameter reference; 0 when none. */
    uint8_t argument_count; /* APPLICATION: number of retained arguments. */
    uint8_t wrapper; /* APPLICATION: outermost Partial/Required to apply when linked. */
    bool optional; /* The alias, scalar or collection admits undefined. */
} ta_ts_summary;

/* A parameter or result annotation that waits on a loaded type summary: its owner function
 * (an index in program->functions, or a one-based closure id when closure is set), its parameter
 * index (TA_TS_ANNOTATION_RESULT for its result) and the imported type name, in source-owned bytes.
 * A retained result shape has its summary here instead, and once modules link an importing source
 * has that summary on an entry whose owner is the import binding's start. site is the start byte
 * of the annotated function node, so a local call reads the same retained summary by node. */
enum { TA_TS_ANNOTATION_RESULT = UINT8_MAX };
typedef struct ta_ts_annotation {
    struct ta_ts_annotation *next;
    ta_bytes name;
    uint32_t owner;
    uint32_t site;
    uint8_t parameter;
    bool closure;
    bool imported;
    bool deferred_result; /* name names an imported alias application whose result waits for link. */
    ta_ts_summary *summary;
    uint8_t argument_count;
    ta_ts_summary *arguments[2];
} ta_ts_annotation;

/* A type-only import binding, and the value-import edge it follows when one exists. */
typedef struct ta_type_import {
    ta_bytes original, specifier;
    uint32_t target;
    const ta_ts_summary *summary;
} ta_type_import;

enum { TA_TYPE_NAME_DECLARATION, TA_TYPE_NAME_IMPORT };
/* A TypeScript type name a source declares or imports: scope_end zero means the whole source. */
typedef struct ta_ts_declaration {
    struct ta_ts_declaration *next;
    ta_bytes name;
    uint32_t scope_begin, scope_end;
    uint32_t source; /* The source whose facts own this declaration. */
    ta_ts_summary *summary;
    ta_type_import *import; /* TA_TYPE_NAME_IMPORT only. */
    uint8_t kind;
} ta_ts_declaration;

/* A literal as written, and which: TA_WORD (a name, interned as its text), TA_LITERAL_STRING
 * (quoted, decoded), TA_LITERAL_NUMBER, TA_LITERAL_REGEX, TA_TEMPLATE_CHUNK (cooked) or TA_TEMPLATE_RAW. */
typedef struct {
    ta_bytes text;
    uint8_t kind;
} ta_literal;

/* A literal whose pattern the program's regular-expression section holds: a regular expression
 * literal, or a string passed straight to search(). input is the name in a literal's
 * .test(name[0]), which a DFA over the command line's input may match (literal.c). */
typedef struct ta_literal_site {
    struct ta_literal_site *next;
    ta_literal literal;
    ta_bytes input;
    uint32_t offset;
} ta_literal_site;

/* What the compiler keeps of a source once its parse is gone: the type names it declares, the
 * resolve pass's tables (lower-tree.h), its patterns in order, and whether it names search or
 * RegExp. */
/* The families of intrinsics an image builds only when its program can reach them, as the bits of
 * tinyscript.intrinsics (d-intrinsic-families): typed (ArrayBuffer, DataView, %TypedArray%, the typed
 * arrays, TextEncoder and TextDecoder), proxy (Proxy), collections (Map, Set, WeakMap, WeakSet and
 * WeakRef; since the section's version 2; and DisposableStack and AsyncDisposableStack, which no older image names), date (Date; since version 3), web (DOMException, which atob,
 * btoa and a host's reply can throw; since version 4) and url (URL and URLSearchParams, whose
 * prototype has native setters; since version 5). TA_FAMILIES_KNOWN[v] is
 * the bits version v knows: an image of an older version builds the families it could not name. */
enum { TA_FAMILY_TYPED = 1u, TA_FAMILY_PROXY = 2u, TA_FAMILY_COLLECTIONS = 4u, TA_FAMILY_DATE = 8u, TA_FAMILY_WEB = 16u,
       TA_FAMILY_URL = 32u, TA_FAMILY_TEMPORAL = 64u, TA_FAMILY_INTL = 128u, TA_FAMILY_ALL = 255u, TA_FAMILIES_VERSION = 6 };
static const uint8_t TA_FAMILIES_KNOWN[TA_FAMILIES_VERSION + 1] = {0, 3u, 7u, 15u, 31u, 63u, 255u};

typedef struct {
    ta_ts_declaration *type_names;
    ta_ts_annotation *annotations; /* Owners whose parameter or result annotation waits for type links. */
    struct ta_tree_facts *tree_facts;
    ta_literal_site *literals;
    bool names_search, names_regexp;
    bool this_value; /* It uses this other than as this.name: in a Script, the global object as a value. */
    bool names_proxy; /* It names Proxy, whose traps take up to four arguments (target, key, value, receiver). */
    uint8_t families; /* The intrinsic families its text can reach (TA_FAMILY_*). */
    /* One past where it first names requestAsync (tinyscript:host's, whose promise needs the promise
     * driver); 0 for none. The host wrapper's own naming does not count (ta_link_promise). */
    uint32_t request_async;
    uint32_t promise; /* One past where it first names Promise or async; 0 for none. */
    uint32_t closure_first, closure_last; /* The program's closures its scan made. */
} ta_source_facts;

enum { TA_JS_CALLABLE = 1, TA_JS_GENERATOR, TA_JS_ASYNC, TA_JS_ASYNC_GENERATOR, TA_JS_CONSTRUCTOR, TA_JS_CLASS, TA_JS_DERIVED };

/* A formal parameter beyond a plain name: one past the start bytes of its pattern and of its
 * initializer, 0 for none. */
typedef struct { uint32_t pattern, initializer; } ta_parameter_form;

/* Prepared machine continuations. Targets are local step indices; count continues into the next
 * piece or the body's implicit return. UINT32_MAX is no handler. All lanes are machine types. */
typedef struct {
    uint32_t target, base;
    uint8_t result;
} ta_continuation_edge;

typedef struct {
    uint32_t node, index;
    uint32_t height, pops;
    const uint8_t *arguments;
    uint32_t handler, handler_base;
    ta_continuation_edge branch;
    uint32_t branch_count;
    const ta_continuation_edge *branches;
    uint8_t kind, result;
    /* Leaders are structural entries/targets and language suspension resume entries. */
    bool suspend, leader;
} ta_continuation_step;

typedef struct {
    uint32_t count, maximum;
    ta_continuation_step *steps;
} ta_continuation_plan;

/* Selected operational bytes are linked in place; tail transfers retain their engine proof. */
typedef struct {
    ta_bytes code;
    bool tail;
} ta_continuation_selection;

/* WebAssembly selection borrows raw operational leaf bytes from program code. The ordinary
 * linker patches them in place. Pieces are linked in reverse emission order. */
typedef struct ta_continuation_piece {
    const struct ta_continuation_piece *previous;
    ta_continuation_plan plan;
    ta_continuation_selection *selected;
} ta_continuation_piece;

/* Ordinary WebAssembly roots retain selection facts, not instructions. Values share immutable
 * operand tails; calls keep symbolic definition edges until the module's collection closure. */
typedef struct ta_root_value {
    const struct ta_root_value *previous;
    const uint8_t *after;
    uint32_t depth, ordinal;
    uint8_t lane;
} ta_root_value;

typedef struct ta_root_call {
    const struct ta_root_call *previous;
    const ta_root_value *pending;
    const uint8_t *at;
    const uint32_t *resolved; /* Definition fixup's late module index; NULL for runtime/table calls. */
    uint32_t ordinal;
    bool runtime, reachable;
} ta_root_call;

enum { TA_ROOT_READ_LOCAL, TA_ROOT_WRITE_LOCAL, TA_ROOT_READ_GLOBAL, TA_ROOT_WRITE_GLOBAL,
       TA_ROOT_LEAVE, TA_ROOT_LAND };
typedef struct {
    uint32_t first_call, last_call; /* Outermost loop's half-open call ordinal range. */
} ta_root_loop;

typedef struct ta_root_site {
    const struct ta_root_site *previous;
    const ta_root_loop *loop;
    const uint8_t *at;
    uint8_t kind, lane;
    uint16_t index; /* Local only, bounded by TA_MAX_LOCALS; global indices remain uint32_t. */
    union {
        struct { uint32_t region, calls; } local; /* Straight-line region and preceding calls. */
        struct { uint32_t index, length; } global; /* Encoded global access: at most six bytes. */
    } access;
} ta_root_site;

_Static_assert(TA_MAX_LOCALS <= UINT16_MAX, "root local indices fit in uint16_t");
_Static_assert(sizeof(ta_root_site) <= 4 * sizeof(void *) + 8, "root sites keep their original size");

typedef struct {
    const ta_root_value *values;
    const ta_root_call *calls;
    const ta_root_site *sites;
    uint32_t value_count, call_count, site_count;
    uint32_t region; /* Monotone across pieces; control boundaries invalidate dominating writes. */
    bool unreachable;
} ta_root_selection;

typedef struct ta_root_body {
    const struct ta_root_body *previous;
    ta_bytes code;
    ta_root_selection selection;
    const ta_continuation_piece *pieces; /* Exact machine facts already present at completion. */
    uint32_t owner; /* Physical function-table index, not the body's source-definition owner. */
} ta_root_body;

enum { TA_FRAME_LOCAL_INTERVALS = 256 };
typedef struct {
    uint32_t first, last;
} ta_frame_interval;

/* Compilation-only facts for one complete prepared WebAssembly body. The bytes live in the
 * compilation arena through final emission; a missing or mismatched fact means all locals.
 * Only WebAssembly compilation allocates records: ordinary function tables keep their size. */
typedef struct ta_frame_live {
    const struct ta_frame_live *previous;
    ta_bytes code;
    const ta_continuation_piece *pieces;
    const ta_frame_interval *intervals; /* Optional final-graph point ranges, one per local. */
    uint32_t count; /* UINT32_MAX: conservative locals, but code identity and pieces still apply. */
    uint8_t locals[];
} ta_frame_live;

/* Source-only facts, completed before either backend lowers a body. Zero is bottom (no
 * contribution yet), TA_DYNAMIC is top; only number, boolean and string are scalar proofs.
 * These are not declared contracts and must never be used as entry guards. */
typedef struct {
    uint8_t parameters[TA_MAX_PARAMETERS];
    uint8_t result;
    bool escapes, closed, result_proven;
} ta_function_summary;

/* A private multi-result entry's ordered result types, allocated only for entries with more than
 * one result; ordinary functions keep the single result_type field and leave this NULL. */
typedef struct ta_ir_result_shape {
    uint8_t count;
    uint8_t types[];
} ta_ir_result_shape;

typedef struct {
    ta_bytes name;
    ta_bytes parameters[TA_MAX_PARAMETERS];
    uint8_t parameter_types[TA_MAX_PARAMETERS];
    ta_parameter_form *parameter_forms; /* Lazily allocated: patterns and initializers. */
    uint8_t rest_parameter; /* One-based index of a rest parameter, 0 for none. */
    bool names_arguments; /* Reads its arguments object: its own code or its arrows' names arguments. */
    /* Its locals' types (ta_append_local_type, ta_local_type): the first TA_INLINE_LOCAL_TYPES here, the
     * rest to TA_MAX_LOCALS in a block of the compilation's arena, taken when a function first needs it. */
    uint8_t local_types[TA_INLINE_LOCAL_TYPES];
    uint8_t *more_local_types;
    bool frame_full; /* A local was refused past TA_MAX_LOCALS (ta_append_local_type). */
    uint32_t parameter_count;
    uint32_t inferred_parameters; /* Unannotated formals initially specialized as Numbers. */
    uint32_t local_count;
    uint32_t source;
    uint32_t body; /* The start byte of its body: a block's brace, or a concise arrow body. */
    uint32_t end; /* The byte its function ends at. */
    uint8_t result_type;
    const ta_ir_result_shape *result_shape; /* Private multi-result entry; NULL for ordinary ABI. */
    uint8_t result_contract; /* Explicit scalar annotation, independent of a generic entry's ABI. */
    /* An explicit scalar result that also admits undefined (`number | undefined`): every return
     * checks it as result_contract would, and the result stays tagged. 0 for none. */
    uint8_t result_optional;
    uint8_t code_needs; /* TA_CODE_NEEDS_* of this body alone, never a union over functions. */
    bool exported;
    /* Explicit dispatch policy, supplied by the protocol builder, never inferred from code. */
    bool dispatch_bypass, dispatch_native;
    uint8_t dispatch_hook_count;
    uint32_t dispatch_hooks[4];
    /* A module's function declaration whose name is written (d-module-function-binding): a module
     * binding holds it, which the start sets before any module runs; ta_find_function skips it. */
    bool rebound;
    /* A closure's generic entry (protocol.c): its name is the closure's own, which only the closure's
     * binding of it reaches, so ta_find_function skips it too. */
    bool closure_entry;
    /* A body lowered as a dispatch wrapper over its generic entry (an exported async function, or
     * one naming arguments): it returns the generic entry's result without suspending itself. */
    bool wrapper;
    bool infer_result;
    bool arguments_main;
    bool generator;
    bool async; /* An async function: a generator body the promise driver steps (27.7). */
    bool async_generator; /* Also async: a generator body whose requests the async generator driver queues (27.6). */
    bool script;
    bool declarations_only; /* A script's declare entry: its declarations, none of its statements. */
    uint8_t evaluator; /* A generated body of import(): TA_EVALUATOR_MODULE evaluates its source, _REFUSAL traps. */
    uint8_t callable_kind, source_arity;
    /* The arguments a call can pass it that it reads, plus one: its formals; 0 for every argument (it
     * names arguments, has a rest parameter or is an implicit derived constructor). A spread call
     * wider than the frame drops the rest (d-wide-spread). */
    uint8_t argument_reach;
    uint32_t name_offset;
    ta_literal inferred_name; /* The name it gets where it is defined (named evaluation); empty for none. */
    uint32_t text_start, text_end;
    ta_bytes code;
    ta_bytes bc_code; /* Direct register bytecode payload (src/emit-bc.c), empty for a WebAssembly target. */
    /* A leaf's body kept for inlining (lower-tree-inline.c), in the compilation's arena; NULL: none. */
    const struct ta_inline_body *inline_body;
    /* A private specialized body's descriptor (specialize.c): NULL for a source or generated entry. */
    const struct ta_specialization_variant *specialization;
    ta_function_summary *summary; /* Compilation-arena facts; never serialized into an image. */
} ta_function;

/* The compiler and final emitter must agree before either selects a continuation body. The
 * module body is identified by its actual function, never a generic entry's source owner. */
static inline bool ta_function_suspends(const ta_function *function, const ta_function *module_body)
{
    if (function->wrapper) return false;
    bool suspends = function->generator || function->async ||
        function->callable_kind == TA_JS_GENERATOR || function->callable_kind == TA_JS_ASYNC ||
        function->callable_kind == TA_JS_ASYNC_GENERATOR || function == module_body;
    return suspends && !(function->exported && function->generator && !function->async);
}

/* The type of the function's local at index (code.c). */
uint8_t ta_local_type(const ta_function *fn, uint32_t index);

typedef struct ta_module_binding {
    struct ta_module_binding *next;
    ta_bytes name;
    ta_literal literal;
    uint64_t bits;
    uint32_t source, index, begin, end, flag;
    uint32_t function; /* One-based: the rebound function whose value the start stores in it, or 0. */
    uint8_t type;
    /* TA_ARRAY for a const whose initializer is an array literal: once set, its tagged value is
     * always that array, whatever its annotation says; else 0. */
    uint8_t holds;
    bool writable, exported, hoisted;
} ta_module_binding;

typedef struct ta_image_layout {
    const struct ta_image_layout *previous, *bucket_next;
    uint32_t index, hash, count, names[];
} ta_image_layout;

typedef struct {
    const ta_module_binding *bindings;
    uint32_t binding_count, flag_count, start_function;
    uint32_t module_body; /* One-based: the async body a top-level await runs the module steps in, or 0. */
    const ta_function *functions;
    uint32_t count;
    uint32_t entry_source;
    const uint32_t *table_functions; /* Zero denotes null; other entries are definition index + 1. */
    uint32_t table_count;
    uint32_t call_arity;
    const uint16_t *coercions; /* Optional adapter definition + 1, indexed by intrinsic. */
    uint32_t dispatch, definition_driver, own_value_driver, iterable_driver; /* One-based WASM function indices of property call entries. */
    const uint32_t *compact_dispatch; /* Compilation-only definition indices, indexed by supplied count; 0 is absent. */
    ta_bytes data;
    const ta_tinyscript_source *sources;
    uint32_t source_count;
    /* Per source, whether the program read it: a source it did not (an --import-candidates module)
     * keeps its text in tinyscript.modules, for ShadowRealm's importValue to compile at run time. */
    const bool *read;
    bool debug;
    bool input_memory;
    bool export_memory;
    bool exception_tag;
    const ta_image_layout *layouts;
    const ta_frame_live *frame_liveness; /* Compilation-only: never serialized. */
    const ta_root_body *root_bodies; /* Ordinary WebAssembly selection facts, never serialized. */
    bool wasm_undefined_global; /* Append an immutable boxed undefined, outside the realm's mutable slots. */
    const uint16_t *imports;
    uint32_t import_count;
    ta_bytes regexps; /* tinyscript.regexp's body after its version: the count, then each program. */
    ta_bytes namespaces; /* tinyscript.namespace's body after its version: the descriptors. */
    ta_bytes positions; /* tinyscript.positions's body after its version: source names, then entries. */
    ta_bytes bc_positions; /* tinyscript.bc-positions's body after its version: register bytecode sites. */
    const ta_tinyscript_session_variable *session_variables; /* The request's, for tinyscript.session-variables. */
    uint32_t session_variable_count;
    uint32_t literal_base; /* A linked image's: its literal references start here, its data at 0. */
    uint32_t target; /* ta_tinyscript_target from the compile request. */
    uint8_t families; /* The intrinsic families its program can reach (tinyscript.intrinsics). */
} ta_image;

/* Compact 8-byte register bytecode (Backend A: src/emit-bc.c writes it, ta_run_bc runs it).
 * Operates directly on frame->locals[0..frame_width-1] (locals, temporaries, and constants).
 * Generated from /tinyscript/bytecode in spec/tinyscript.xml (spec/bc.xsl). */
#include "bc.inc"

typedef struct {
    uint8_t opcode;
    uint8_t cost;
    uint8_t dst;
    uint8_t a;
    uint8_t b;
    uint8_t c;
    uint16_t aux;
} ta_bc_op;

_Static_assert(sizeof(ta_bc_op) == 8, "ta_bc_op is 8 bytes");

/* A 32-bit operand kept in aux (low half), b and c: a far jump's target in its TA_BC_FAR_TARGET,
 * and a pooled constant's index in TA_BC_CONST. */
static inline uint32_t ta_bc_wide_operand(const ta_bc_op *op)
{
    return (uint32_t)op->aux | (uint32_t)op->b << 16 | (uint32_t)op->c << 24;
}

/* Where an instruction's operand list starts in its function's bc_args: a call with more than two
 * arguments and a shape write or literal keep it in a (low byte) and b or c (high byte), a dispatch
 * call in c and b. */
static inline uint32_t ta_bc_args_offset(const ta_bc_op *op)
{
    switch (op->opcode) {
        case TA_BC_SHAPE_WRITE: case TA_BC_SHAPE_LITERAL: case TA_BC_DISPATCH_CALL:
            return (uint32_t)op->b | (uint32_t)op->c << 8;
        default: return (uint32_t)op->a | (uint32_t)op->b << 8;
    }
}

/* What the emitter writes and the loader holds an image to (common.c): the operators an integer
 * instruction and the two compares carry in c, and the fused instruction of an intrinsic, 0 for
 * an intrinsic that has none. */
bool ta_bc_is_i32_arith(uint8_t opcode);
bool ta_bc_is_i32_cmp(uint8_t opcode);
bool ta_bc_is_f64_cmp(uint8_t opcode);
uint8_t ta_bc_intrinsic_opcode(uint32_t intrinsic);

/* A compilation (compiler.c). A linked one is code compiled at run time (d-linked-images): its
 * literal references start at literal_base, it has no literal layouts, its calls of an unknown
 * callee take the frame imports, and it always declares the exception tag. */
typedef struct {
    ta_tinyscript_compiler *compiler;
    const ta_tinyscript_compile_request *request;
    ta_tinyscript_compile_result *result;
    uint32_t literal_base;
    uint32_t arity; /* The least frame width: a linked image's program's, whose calls it takes. */
    bool linked;
    bool builtins; /* The built-ins' sources, compiled by tools/compile-builtins.c (d-bc-builtins). */
    ta_wrapped_function wrapped;
    ta_lookup_table *lookup; /* A resumable compile's answers (d-compile-rounds), or NULL. */
    /* A linked compile's cached compiler (an executor's), made in cached_space by ta_compile_linked
     * when *cached is NULL; NULL: compiler, or one in the workspace. */
    ta_tinyscript_compiler **cached;
    ta_tinyscript_buffer cached_space;
} ta_compile_call;
/* A compile of the call's request over its lookup table: what ta_tinyscript_compile does. */
ta_tinyscript_status ta_compile_resolved(const ta_compile_call *call);
ta_tinyscript_status ta_compile_linked(const ta_compile_call *call);

void *ta_spill_allocate(ta_arena *arena, size_t count, size_t alignment);
/* ta_allocate's path past the main gap: an overflow block, or NULL. */
void *ta_allocate_beyond(ta_arena *arena, size_t count);
/* count bytes aligned to alignment (a power of two): bumped from the main gap, inline, and past it
 * from the arena's overflow blocks; NULL when none has room. */
static inline void *ta_allocate(ta_arena *arena, size_t count, size_t alignment)
{
    size_t address = (size_t)(uintptr_t)(arena->data + arena->used);
    size_t padding = (alignment - (address & (alignment - 1))) & (alignment - 1);
    size_t room = arena->capacity - arena->used;
    if (__builtin_expect(padding <= room && count <= room - padding, 1)) {
        arena->used += padding;
        void *result = arena->data + arena->used;
        arena->used += count;
        return result;
    }
    return ta_allocate_beyond(arena, count);
}
/* The most an arena can still give: its gap, or without bound when overflow blocks take what the
 * gap cannot (their ceiling refuses the rest). For checks only, never as room to write into. */
static inline size_t ta_arena_room(const ta_arena *arena)
{
    return arena->spill ? SIZE_MAX : arena->capacity - arena->used;
}
/* Gives back the last bytes of an allocation that ends at end, when it was the main block's last;
 * an allocation in an overflow block keeps them until the next collection. */
void ta_arena_trim(ta_arena *arena, const void *end, size_t bytes);
/* Room at the heap's end for a result of unknown length is the main gap, {data + used, capacity -
 * used, 0}. A writer that filled it asks ta_heap_room_grow for a block of twice the room from the
 * overflow path (d-heap-sizing) and writes again; false without overflow blocks or past the
 * ceiling. ta_heap_room_keep keeps what was written: in the main gap its bytes join the payloads,
 * an overflow block's are reserved already. */
bool ta_heap_room_grow(ta_arena *arena, ta_buffer *room);
void ta_heap_room_keep(ta_arena *arena, const ta_buffer *room);
/* Lowers an arena's top by bytes (handles and linear memory grow down from it): from the gap, or,
 * once a heap from the allocator has sent its payloads to overflow blocks, from the gap they left
 * or a new main block. */
bool ta_spill_lower_top(ta_arena *arena, size_t bytes);
static inline bool ta_arena_lower_top(ta_arena *arena, size_t bytes)
{
    if (bytes > arena->capacity - arena->used) return ta_spill_lower_top(arena, bytes);
    arena->capacity -= bytes;
    return true;
}
/* Up to four words, read whole before any is written, the last ones overlapping the first: no loop
 * for the short copies that are most of them (the collector's objects, strings, frames), and right
 * for any overlap. */
static inline void ta_copy_short(uint8_t *output, const uint8_t *input, size_t length)
{
    if (length == 0) return;
    if (length >= 16) {
        uint64_t first[2], last[2];
        __builtin_memcpy(first, input, sizeof first);
        __builtin_memcpy(last, input + length - sizeof last, sizeof last);
        __builtin_memcpy(output, first, sizeof first);
        __builtin_memcpy(output + length - sizeof last, last, sizeof last);
    } else if (length >= 8) {
        uint64_t first, last;
        __builtin_memcpy(&first, input, sizeof first);
        __builtin_memcpy(&last, input + length - sizeof last, sizeof last);
        __builtin_memcpy(output, &first, sizeof first);
        __builtin_memcpy(output + length - sizeof last, &last, sizeof last);
    } else if (length >= 4) {
        uint32_t first, last;
        __builtin_memcpy(&first, input, sizeof first);
        __builtin_memcpy(&last, input + length - sizeof last, sizeof last);
        __builtin_memcpy(output, &first, sizeof first);
        __builtin_memcpy(output + length - sizeof last, &last, sizeof last);
    } else {
        uint8_t first = input[0], middle = input[length / 2], last = input[length - 1];
        output[0] = first;
        output[length / 2] = middle;
        output[length - 1] = last;
    }
}
enum { TA_COPY_SHORT = 32 };
/* ta_copy past TA_COPY_SHORT bytes. */
void ta_copy_long(void *destination, const void *source, size_t length);
/* A copy between ranges that may overlap, as memmove: a short one inline. */
static inline void ta_copy(void *destination, const void *source, size_t length)
{
    if (length <= TA_COPY_SHORT) ta_copy_short(destination, source, length);
    else ta_copy_long(destination, source, length);
}
void ta_zero(void *destination, size_t length);
ta_bytes ta_text(const char *text);
bool ta_has_line_break(ta_bytes bytes, size_t start, size_t end);
/* ta_equal past their first test: lengths alike, data apart. */
bool ta_equal_units(ta_bytes left, ta_bytes right);
/* Whether two byte strings are the same. */
static inline bool ta_equal(ta_bytes left, ta_bytes right)
{
    if (left.length != right.length) return false;
    return left.data == right.data || !left.length || ta_equal_units(left, right);
}
/* An image literal's UTF-16 units: a little-endian count of units, then the units. Inline: string
 * compares read one per operand. */
static inline bool ta_literal_utf16_at(ta_bytes data, uint32_t ref, ta_bytes *units)
{
    if (data.length < 4 || ref > data.length - 4) return false;
    const uint8_t *header = data.data + ref;
    uint32_t count = 0;
    for (unsigned i = 0; i < 4; ++i) count |= (uint32_t)header[i] << (8 * i);
    if (count > (data.length - ref - 4) / 2) return false;
    *units = (ta_bytes){header + 4, 2 * (size_t)count};
    return true;
}
/* "length" as a literal's UTF-16 units hold it: a read by that name gives the built-in key (TA_FIELD_LENGTH). */
static const uint8_t ta_length_units[] = {'l', 0, 'e', 0, 'n', 0, 'g', 0, 't', 0, 'h', 0};
bool ta_image_field_name(ta_bytes units);
void ta_write(ta_writer *writer, ta_bytes bytes);
/* A counting buffer: every write into it fails, as into a full buffer, and adds its length to the
 * buffer's (SIZE_MAX once past it), so a pass that writes into one learns how many bytes it writes.
 * A pass a LIMIT stopped runs again over one to say how large an output it needs. */
extern uint8_t ta_counting_mark[1];
static inline ta_buffer ta_counting_buffer(void) { return (ta_buffer){ta_counting_mark, 0, 0}; }
static inline bool ta_counting(const ta_buffer *buffer) { return buffer->data == ta_counting_mark; }
/* The bytes a counting buffer counted; 0 when past SIZE_MAX. */
static inline size_t ta_counted(const ta_buffer *buffer) { return buffer->length == SIZE_MAX ? 0 : buffer->length; }
/* Whether a writer ran out of room: a counting buffer's never does. */
static inline bool ta_writer_full(const ta_writer *writer) { return writer->failed && !ta_counting(writer->output); }
/* n bytes counted as written, by a writer that already failed (into a counting buffer, its count). */
static inline void ta_write_counted(ta_writer *writer, size_t n)
{
    if (writer->failed) ta_write(writer, (ta_bytes){NULL, n});
}
void ta_write_byte(ta_writer *writer, uint8_t value);
void ta_write_unsigned(ta_writer *writer, uint32_t value);
void ta_write_signed64(ta_writer *writer, uint64_t bits);
void ta_write_signed(ta_writer *writer, int32_t value);
typedef union { double number; uint64_t bits; } ta_binary64;
static inline double ta_binary64_nan(void) { return (ta_binary64){.bits = UINT64_C(0x7ff8000000000000)}.number; }
static inline double ta_binary64_infinity(void) { return (ta_binary64){.bits = UINT64_C(0x7ff0000000000000)}.number; }

/* Negative quiet-NaN space is private to tagged lanes. Numerical NaNs are
 * canonicalized on entry. Every non-Number carries a signed i32 payload. */
static inline uint64_t ta_tag_prefix(uint8_t kind)
{
    return UINT64_C(0xfff9000000000000) | ((uint64_t)kind << 32);
}

/* Private initial value in the final capture of a method with [[HomeObject]].
 * The ordinary lexical TDZ sentinel is ta_tag_prefix(0). */
static inline uint64_t ta_unbound_home(void)
{
    return ta_tag_prefix(0) | UINT64_C(1);
}

static inline uint8_t ta_tag_kind(uint64_t bits)
{
    if ((bits >> 40) != UINT64_C(0xfff900)) return TA_NUMBER;
    uint8_t kind = (uint8_t)(bits >> 32);
    return kind == TA_ITER_RESULT ? TA_RECORD : kind;
}

void ta_write_double(ta_writer *writer, double value);
void ta_write_text(ta_writer *writer, const char *text);
void ta_write_decimal(ta_writer *writer, uint32_t value);
/* The bytes a wrapper put before a source's original text; 0 for a source as given. */
uint32_t ta_source_shift_of(const ta_compilation *compilation, uint32_t source);
/* A file by name, as the request's files or the lookup table answer: OK with its text,
 * INVALID for a missing file (or one asked of the host, the table blocked), LIMIT when the table
 * has no room. */
ta_tinyscript_status ta_read_file(ta_compilation *compilation, ta_bytes name, ta_bytes *text);
/* Whether the compile can look a file up by name at all. */
bool ta_can_lookup(const ta_compilation *compilation);
void ta_fail(ta_compilation *compilation, ta_tinyscript_status status,
             ta_tinyscript_diagnostic diagnostic);
/* A source while its parse is alive: its tree, its text and index, and its facts. */
typedef struct ta_source_tree {
    const struct ta_syntax *syntax;
    ta_bytes text;
    uint32_t source;
    ta_source_facts *facts;
} ta_source_tree;

/* A source to scan: parsed, checked and resolved into output, then read by read (NULL: none) while
 * its tree is alive, with context. */
typedef struct {
    ta_compilation *compilation;
    ta_source_facts *output;
    uint32_t source;
    bool (*read)(const ta_source_tree *tree, void *context);
    void *context;
} ta_scan_request;

/* A scanner over grant_size bytes of the arena, or, with grant_size 0, one that starts small and
 * takes blocks from the arena's end as its parses need them, until ta_scanner_stop_growing: only
 * while nothing gives back the arena's end below a block it took. */
ta_tinyscript_compiler *ta_scanner_open(ta_arena *arena, size_t grant_size);
/* The blocks taken so far stay the scanner's; it takes no more. */
void ta_scanner_stop_growing(ta_tinyscript_compiler *scanner);
/* Opens the engine again over its grant and the blocks it took, every chunk free: only while no
 * parser of it is alive. */
bool ta_scanner_reset(ta_tinyscript_compiler *scanner);
bool ta_scan(ta_tinyscript_compiler *scanner, ta_scan_request request);
/* What ta_emit did: wrote the image, or wrote none because the image's buffer or the workspace ran
 * out first. */
typedef enum { TA_EMITTED, TA_EMIT_IMAGE_FULL, TA_EMIT_WORKSPACE_EXHAUSTED } ta_emit_outcome;
ta_emit_outcome ta_emit(const ta_image *image, ta_buffer *output, ta_arena *arena);

typedef struct {
    uint32_t classes, transitions, accepting, width;
    bool end_only, reverse;
} ta_regex_table;

typedef struct {
    ta_bytes pattern;
    bool ignore_case, reverse;
    uint32_t flags; /* The literal's flags as regexp.h's ta_regexp_flag set. */
} ta_regex_request;
bool ta_identifier_string(ta_bytes text, ta_buffer *units);
bool ta_valid_utf8(ta_bytes text);
bool ta_source_point(ta_bytes text, size_t *position, uint32_t *point);
bool ta_identifier_point(ta_bytes text, size_t *position, uint32_t *point);
void ta_write_utf8_point(ta_writer *out, uint32_t point);
bool ta_equals_ascii(ta_bytes utf16, ta_bytes ascii);
bool ta_string_decode(ta_bytes literal, ta_buffer *units);
bool ta_template_decode(ta_bytes text, ta_buffer *units);
bool ta_template_raw(ta_bytes text, ta_buffer *units);
/* String iteration consumes a valid surrogate pair together. A lone
 * surrogate is itself an element, including at the end of the string. */
static inline uint32_t ta_next_codepoint(ta_bytes units, size_t *cursor)
{
    uint32_t high = (uint32_t)units.data[*cursor] | ((uint32_t)units.data[*cursor + 1] << 8);
    *cursor += 2;
    if (high < 0xd800 || high > 0xdbff || *cursor == units.length) return high;
    uint32_t low = (uint32_t)units.data[*cursor] | ((uint32_t)units.data[*cursor + 1] << 8);
    if (low < 0xdc00 || low > 0xdfff) return high;
    *cursor += 2;
    return 0x10000 + ((high - 0xd800) << 10) + low - 0xdc00;
}

typedef enum { TA_URI_ENCODE, TA_URI_DECODE, TA_URI_ENCODE_COMPONENT, TA_URI_DECODE_COMPONENT,
               TA_LEGACY_ESCAPE, TA_LEGACY_UNESCAPE, TA_REGEXP_ESCAPE } ta_escape_operation;
/* If the input can be returned verbatim, output remains empty. */
ta_tinyscript_status ta_string_uri(ta_escape_operation operation, ta_bytes input, ta_buffer *output);
ta_tinyscript_status ta_string_legacy_escape(ta_escape_operation operation, ta_bytes input, ta_buffer *output);
ta_tinyscript_status ta_string_regexp_escape(ta_bytes input, ta_buffer *output);
bool ta_string_utf8(ta_bytes units, ta_buffer *output);
bool ta_compile_regex(ta_regex_request request, ta_buffer *data, ta_regex_table *table);

#endif
