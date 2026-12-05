/* Private compiler interface: the reader, programs, function bodies, expressions and the functions
 * compiler modules share. */
#ifndef TA_TINYSCRIPT_COMPILER_INTERNAL_H
#define TA_TINYSCRIPT_COMPILER_INTERNAL_H

#include "internal.h"
#include "bigint.h"
#include "number.h"
#include "instructions.inc"
#include "array-visitors.inc"

typedef struct {
    ta_compilation *compilation;
    const ta_tokens *source;
    uint32_t source_index;
    uint32_t position;
} ta_reader;


/* What an import or export names, once followed through re-exports: a
 * module binding, a top-level function, or only a TypeScript type. */
enum { TA_RESOLVED_NONE, TA_RESOLVED_VALUE, TA_RESOLVED_TYPE, TA_RESOLVED_AMBIGUOUS };
typedef struct {
    const ta_module_binding *binding;
    uint32_t function;
    uint8_t kind;
} ta_resolution;

typedef struct {
    uint32_t source;
    uint32_t target;
    ta_bytes original;
    ta_bytes name;
    ta_resolution resolved; /* Filled once the inventory is complete. */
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
    bool type;
} ta_export_entry;

typedef struct ta_call_site {
    struct ta_call_site *previous;
    uint8_t *operand;
    uint32_t function;
} ta_call_site;

/* A source position for the instructions from `at` on, to the next site (tinyscript.positions):
 * the token at byte `offset` of source `source`. Kept in code order and moved with the code, as
 * call sites are. */
typedef struct ta_position_site {
    struct ta_position_site *previous;
    uint8_t *at;
    uint32_t source, offset;
} ta_position_site;

typedef struct {
    ta_bytes name;
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
    bool writable;
} ta_capture;

typedef struct ta_class_field {
    struct ta_class_field *next;
    uint32_t index, after, initializer;
    uint8_t kind;
    bool name_value;
    bool brand; /* The class's private brand: its table's first entry, added before its fields. */
} ta_class_field;

/* A class element's private name (ECMA-262 15.7.3, PrivateBoundIdentifiers): its key token,
 * whether it is static, what it declares (TA_PRIVATE_*) and, for an accessor, TA_METHOD_GET or _SET. */
typedef struct { uint32_t key; bool is_static; uint8_t kind, accessor; } ta_private_declaration;

typedef struct {
    ta_function source;
    ta_class_field *fields;
    uint32_t owner, after, capture_count, named_class;
    ta_capture *captures;
    bool arrow, expression, declaration, implicit_derived, method, home, initializer, static_block;
} ta_lexical;

/* A private numeric environment can live in its owner's WASM frame. A seed
 * refers to a factory argument, or holds the value of a numeric literal. */
typedef struct { uint32_t argument; double number; } ta_capture_seed;
typedef struct {
    ta_function code;
    uint32_t arguments, captures;
    ta_capture_seed seeds[TA_MAX_PARAMETERS];
} ta_private_worker;

typedef struct ta_module_step {
    struct ta_module_step *next;
    const ta_module_binding *binding;
    uint32_t begin, end;
    bool pattern; /* A declarator whose target is a pattern. */
} ta_module_step;

typedef struct ta_dependency {
    struct ta_dependency *next;
    uint32_t source;
} ta_dependency;

typedef struct {
    ta_module_step *first, *last;
    ta_dependency *dependency, *last_dependency;
    bool awaits; /* The module's top level awaits ([[HasTLA]], ta_top_level_await). */
} ta_module_plan;

/* A call site's target before linking: a function's index, UINT32_MAX for
 * a construction, or one of these (a visitor adds its key to TA_CALL_VISITOR). */
enum { TA_CALL_DISPATCH = 0x40000000, TA_CALL_VISITOR = TA_CALL_DISPATCH + 1 };
/* A lowered library body (ta_lowered_visitors) adds its index to TA_CALL_LOWERED; linking compiles
 * the bodies a program calls, each once (d-library-bodies). */
static const uint32_t TA_CALL_LOWERED = UINT32_MAX - 16;
/* A JSON call's operator carries its route above the intrinsic: the guest body directly, or the
 * native call with the guest body when it returns null (d-json-guest). */
enum { TA_JSON_GUEST = 0x100, TA_JSON_FALLBACK = 0x200 };

/* One entry an emission set: a definition made addressed, or a function's
 * assumed result. */
typedef struct { uint32_t index; bool assumed; } ta_emission_undo;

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
} ta_namespace_plan;

typedef struct {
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
    /* The tables grow in the compilation's arena (ta_grow_table); each
     * capacity counts entries. functions, assumed_results and workers are
     * parallel; addressed and table_functions are sized once the closures
     * are known. */
    ta_function *functions;
    uint8_t *assumed_results;
    ta_import *imports;
    ta_tokens **sources; /* Each source's tokens stay where they are as the table grows. */
    uint32_t function_count, function_capacity, import_capacity, closure_capacity, source_capacity;
    uint32_t definitions, closure_count, array_visitor, species_result, promise_driver, async_generator_driver;
    bool uses_promise; /* The program names Promise: it links the promise driver. */
    uint32_t promise_source; /* One-based: the promise driver's module, a source of the compilation's own. */
    uint32_t async_generator_source; /* One-based: the async generator driver's module, when the program has an async generator. */
    uint32_t wide_lowered[TA_LOWERED_COUNT]; /* Lowered members the wider visitor calls by name. */
    uint64_t wide_named; /* Bit k: the program names ta_wide_visitor_names[k]; it links the lowered bodies they reach. */
    bool names_string; /* The program names the String global. */
    bool names_number; /* The program names the Number global. */
    bool dynamic_visitors;
    bool extended_visitors; /* The program names a member of the wider visitor (array-visitors.xsl). */
    ta_lexical **closures;
    ta_private_worker **workers;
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
    uint16_t intrinsics[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint16_t intrinsic_slots[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint32_t intrinsic_count;
    ta_call_site *calls;
    ta_position_site *positions;
    bool *addressed; /* Per definition and closure. */
    uint32_t *table_functions; /* Per table slot: TA_FIRST_GUEST_SLOT, then each definition and closure. */
    /* Every addressed and assumed_results entry an emission set, in order,
     * so ta_restore_emission clears what a discarded emission set. */
    ta_emission_undo *undo;
    uint32_t undo_count, undo_capacity;
    uint32_t table_count;
    uint32_t arity;
    uint32_t dispatch, construct, definition_driver, own_value_driver, iterable_driver;
    uint16_t coercions[TA_ALL_INTRINSICS];
    ta_arena *scratch;
    uint32_t literal_offsets[256]; /* One-based offsets of interned UTF-16 records. */
    uint32_t literal_base; /* Added to every literal reference: nonzero in a linked compilation. */
    bool linked; /* Code compiled at run time (ta_compile_call). */
    const ta_image_layout *layouts, *layout_buckets[64];
    ta_buffer data;
    ta_buffer code;
} ta_program;

/* One-based definition indices; zero means the call target is unknown. */
typedef struct { uint16_t first, second; } ta_targets;

typedef struct {
    ta_bytes name;
    uint32_t slot;
    uint8_t type;
    bool writable;
    ta_targets targets;
    bool cell;
    uint32_t declaration; /* One-based lexical declaration token, or UINT32_MAX for var. */
    uint16_t worker; /* One-based factory id when the environment stays in this frame. */
    bool module;
    uint32_t flag;
    bool imported;
    bool global; /* slot names an interned global object property. */
    bool session; /* slot names a realm slot: a session variable of the request. */
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
} ta_binding;

/* A break or continue and the loop, switch or labelled block it reaches. */
typedef struct {
    const struct ta_loop *target;
    bool stop;
} ta_loop_exit;

enum { TA_CLEANUP_EXITS = 4 };

typedef struct ta_cleanup {
    struct ta_cleanup *parent;
    uint32_t label;
    uint32_t value;
    uint32_t kind;
    uint32_t return_slot; /* One-based, allocated only for a value returned through finally. */
    bool returns;
    /* The branches that leave through it: exit i sets its kind to TA_BREAK_LOOP + i, and its end
     * goes on to the exit's target. */
    ta_loop_exit exits[TA_CLEANUP_EXITS];
    uint32_t exit_count;
} ta_cleanup;

/* A target of break and continue: a loop, a switch, or a labelled block (label_only). The labels
 * written before it are label_count identifier-colon pairs from the token label_first. */
typedef struct ta_loop {
    struct ta_loop *parent;
    uint32_t stop;
    uint32_t next;
    bool breaks;
    bool iterates; /* A loop: continue may name it. */
    bool label_only; /* A labelled block: only a break that names it reaches it. */
    bool closes; /* A for-of that may close its iterator on the way out. */
    uint32_t label_first;
    uint32_t label_count;
} ta_loop;

typedef struct {
    ta_function *function;
    const ta_function *generic_source;
    uint32_t owner;
    ta_lexical *lexical;
    ta_cleanup *cleanup;
    ta_loop *loop;
    uint32_t labels;
    uint32_t temporary_slots[4]; /* One-based scratch slots for Number and managed references. */
uint16_t argument_slots[TA_MAX_LOCALS];
uint32_t argument_slot_count;
/* Temporaries that end with their statement (ta_temporary_local): the live ones, newest last
 * (UINT16_MAX for one a binding kept), and the frame slots free to be taken again. */
uint16_t live_temporaries[TA_MAX_LOCALS];
uint32_t live_temporary_count;
bool free_locals[TA_MAX_LOCALS];
    ta_binding bindings[TA_MAX_LOCALS];
    uint32_t binding_count;
    bool saw_return;
    bool widen_result, widen_local;
    bool private_disabled, retry_private;
    bool original_intrinsics, effectful;
    bool library;
    bool pattern_assigning; /* Inside the walk of an assignment pattern, whose targets are references. */
    uint32_t reducer; /* One-based proven scalar callback for the linked library body. */
    uint32_t generator; /* One-based: the generator object's local, then a value's and a resume kind's. */
    uint32_t catches; /* Open try blocks with a catch: a host generator's yield there is guarded. */
    uint32_t host_value; /* One-based: the number a host generator's guarded yield resumed with. */
    ta_bytes initializing;
    const ta_reader *reader; /* While ta_compile_body runs: where its throw sites are (ta_mark_token). */
    ta_program *program;
    ta_writer writer;
} ta_body;

/* Whether the body is a generator function's (its own or its generic entry's). */
static inline bool ta_generator_body(const ta_body *body)
{
    return (body->generic_source ? body->generic_source : body->function)->generator;
}

/* Whether the body is an async function's, whose generator the promise driver steps (27.7). */
static inline bool ta_async_body(const ta_body *body)
{
    const ta_function *function = body->generic_source ? body->generic_source : body->function;
    return function->async && !function->async_generator;
}

/* Whether the body is an async generator's, whose requests the async generator driver queues (27.6). */
static inline bool ta_async_generator_body(const ta_body *body)
{
    return (body->generic_source ? body->generic_source : body->function)->async_generator;
}

/* Whether await is an operator in the body: an async function's or an async generator's. */
static inline bool ta_awaits(const ta_body *body)
{
    return (body->generic_source ? body->generic_source : body->function)->async;
}

enum { TA_GROUP, TA_TEMPLATE_GROUP, TA_FUNCTION_CALL, TA_PRIVATE_CALL, TA_MATH_CALL, TA_NUMBER_CALL, TA_CONVERSION_CALL, TA_OBJECT_CALL, TA_METHOD_CALL, TA_BUILTIN_CALL, TA_CONSTRUCT_CALL, TA_VISITOR_CALL, TA_CONCAT_CALL, TA_APPLY_CALL, TA_REDUCER_CALL, TA_REGEX_CALL, TA_COLLECTION_CONSTRUCTOR, TA_COLLECTION_CALL, TA_RECEIVER_CALL, TA_ARRAY_CALL, TA_CLASS_HERITAGE, TA_CLASS_LITERAL, TA_OBJECT_LITERAL, TA_SUPER_KEY, TA_ARRAY_LITERAL, TA_ARRAY_INDEX, TA_OPTIONAL_CHAIN, TA_NEW_TARGET, TA_CONSEQUENT, TA_UNARY, TA_BINARY, TA_YIELD_EXPRESSION, TA_SHORT_CIRCUIT, TA_ALTERNATE, TA_DELETE_EXPRESSION, TA_VOID_EXPRESSION, TA_NUMERIC_PLUS, TA_TYPEOF, TA_NULLISH, TA_ARRAY_WRITE, TA_UPDATE_EXPRESSION };

/* A fallback whose left operand is known to exist is checked by the
 * compiler, then all contributions from the fallback are discarded. */
typedef struct {
    uint32_t undo_count;
    const ta_image_layout *layouts;
    size_t arena_used;
    size_t code_length;
    size_t data_length;
    ta_call_site *calls;
    ta_position_site *positions;
    uint32_t intrinsic_count;
    uint32_t local_count;
    uint32_t temporary_slots[4];
    uint32_t argument_slot_count;
    uint32_t live_temporary_count;
    bool input_memory;
    bool export_memory;
} ta_emission_mark;

/* A logical assignment to a property while its right-hand side is read (lower-assignment.c). */
typedef struct ta_logical_write ta_logical_write;

typedef struct {
    uint8_t kind;
    uint8_t opcode;
    uint8_t precedence;
    uint8_t value_type;
    uint32_t base;
    uint32_t function;
    uint32_t commas;
    uint32_t saved_slot;
    ta_targets targets;
    size_t code_start;
    size_t branch_end;
    union { ta_emission_mark *fallback; ta_regex_table *matcher; ta_logical_write *logical; /* a property target of ??=, ||= or &&= (lower-assignment.c) */ };
    uint8_t accessor;
    bool bare_call;
    ta_class_field *field;
    bool has_object; /* Object literal under construction on the operand stack. */
    uint32_t static_guard; /* A guarded static call (d-patched-builtins): its guard local + 1, the live receiver and callee after it; 0 for none. */
} ta_operator;

typedef struct {
    ta_operator operators[TA_MAX_LOCALS];
    uint8_t types[TA_MAX_LOCALS];
    uint32_t count;
    uint32_t depth;
    bool wants_operand;
    uint32_t shape_field; /* Token immediately after an annotated parameter and dot. */
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
    uint32_t reference_call; /* One-based opening parenthesis of a delayed method call. */
} ta_expression;

enum { TA_FRAME_TARGET = 1, TA_FRAME_SUPER_CALL = 2, TA_FRAME_SUPER_PROPERTY = 4 };

typedef enum { TA_DISCARD_UPDATE, TA_PREFIX_UPDATE, TA_POSTFIX_UPDATE } ta_update_result;
/* ++ or -- on a property reference: TA_OP_F64_ADD or _SUB, and which value it gives. */
typedef struct { uint8_t opcode; ta_update_result result; } ta_member_update_operation;

typedef struct { uint32_t slots[TA_MAX_PARAMETERS]; uint32_t count; } ta_arguments;

/* Small scalar helpers can run in the caller's frame. Their explicit
 * returns become branches to the end of one WebAssembly block with a result. */
typedef enum { TA_NO_INLINE, TA_FALLTHROUGH, TA_RETURN_BLOCK } ta_inline_exit;

enum { TA_LITERAL_NAME, TA_COMPUTED_NAME, TA_LITERAL_VALUE, TA_LITERAL_NAMED_VALUE, TA_LITERAL_PROTO, TA_LITERAL_SPREAD };

typedef enum {
    TA_TOKEN_SCOPE_FUNCTION, TA_TOKEN_SCOPE_SWITCH, TA_TOKEN_SCOPE_BLOCK, TA_TOKEN_SCOPE_IF, TA_TOKEN_SCOPE_ELSE, TA_TOKEN_SCOPE_WHILE, TA_TOKEN_SCOPE_DO, TA_TOKEN_SCOPE_FOR, TA_TOKEN_SCOPE_NATIVE_TRY, TA_TOKEN_SCOPE_NATIVE_CATCH, TA_TOKEN_SCOPE_NATIVE_FINALLY,
} ta_token_scope_kind;
extern const uint8_t ta_host_source[];
extern const uint8_t ta_compiler_source[];


/* reader.c */
ta_token ta_peek(const ta_reader *reader);
bool ta_is(ta_token token, const char *spelling);
bool ta_take(ta_reader *reader, const char *spelling);
/* A construct outside the supported profile, or a limit: TA_TINYSCRIPT_UNSUPPORTED. */
bool ta_error(ta_reader *reader, const char *message);
/* An early error ECMA-262 defines (a SyntaxError before evaluation): TA_TINYSCRIPT_INVALID. */
bool ta_early_error(ta_reader *reader, const char *message);
bool ta_expect(ta_reader *reader, const char *spelling);
bool ta_identifier(ta_reader *reader, ta_bytes *name);
bool ta_collection_types(ta_reader *reader, bool map);
const ta_ts_declaration *ta_type_name_lookup(const ta_tokens *source, const ta_token *type, bool *ambiguous);
void ta_skip_type_span(ta_reader *reader, unsigned kind);
uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset);
bool ta_statement_extent(ta_reader *reader);
bool ta_using_declaration(const ta_reader *reader);

/* hints.c */
const ta_tinyscript_record_layout *ta_host_layout(const ta_reader *reader, ta_bytes function_name, ta_bytes binding);
int32_t ta_host_slot(const ta_tinyscript_record_layout *layout, ta_bytes field);
const ta_token *ta_nested_shape(const ta_reader *reader, const ta_token *field);
int32_t ta_shape_slot(const ta_tokens *source, const ta_token *shape, ta_token field, const ta_token **member);
uint8_t ta_annotation(ta_reader *reader, uint8_t fallback, bool *arguments);
const ta_token *ta_declared_shape(const ta_reader *reader, uint32_t colon, uint8_t type);
uint8_t ta_parameter_type(ta_reader *reader, ta_function *function, unsigned index,
                                 uint8_t fallback, bool *arguments);
bool ta_line_break(const ta_reader *reader);
bool ta_same_line_after(const ta_reader *reader);
bool ta_end_statement(ta_reader *reader);
bool ta_signature(ta_reader *reader, ta_function *function);

/* imports.c */
void ta_include_module(ta_program *program, uint32_t source);
/* Tables that grow in the compilation's arena: a new block from its top,
 * which a restored emission never takes back (ta_grow_table). The reserve
 * functions make room for count entries; false when the arena is spent. */
void *ta_grow_table(ta_arena *arena, ta_bytes old, size_t bytes);
bool ta_reserve_functions(ta_program *program, uint32_t count);
bool ta_reserve_imports(ta_program *program, uint32_t count);
bool ta_reserve_closures(ta_program *program, uint32_t count);
bool ta_reserve_sources(ta_compilation *compilation, ta_program *program, uint32_t count);
/* Makes definition addressed, and a function's assumed result, so a
 * restored emission clears what it set. */
bool ta_address_definition(ta_program *program, uint32_t definition);
bool ta_assume_result(ta_program *program, uint32_t function, uint8_t type);
bool ta_imports(ta_reader *reader, ta_program *program);
bool ta_exports(ta_reader *reader, ta_program *program, bool *handled);
bool ta_add_export(ta_reader *reader, ta_program *program, ta_export_entry entry);
bool ta_exported_type(ta_reader *reader, ta_program *program);
ta_resolution ta_resolve_export(const ta_program *program, uint32_t source, ta_bytes name);
ta_resolution ta_resolve_import(const ta_program *program, const ta_import *item);
bool ta_link_exports(ta_reader *reader, ta_program *program);
bool ta_namespace_text(ta_compilation *compilation, ta_program *program, uint32_t module);
uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name);
bool ta_bigint_token(ta_token token);
const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name);
const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name);
bool ta_add_module_step(ta_reader *r, ta_program *p, const ta_module_binding *binding,
                               uint32_t begin, uint32_t end);
bool ta_module_declaration(ta_reader *r, ta_program *p, bool writable, bool exported, bool hoisted);
bool ta_private_names_valid(const ta_reader *r, uint32_t first);
bool ta_hoist_module_vars(ta_reader *r, ta_program *p, uint32_t first);

/* binding.c */
bool ta_inventory(ta_compilation *compilation, ta_program *program,
                         ta_tinyscript_compiler *scanner);
bool ta_class_named_key(ta_token token, const char *name);
/* The private name the class element starting at token element declares: false for none. */
bool ta_private_element(const ta_reader *reader, uint32_t element, ta_private_declaration *out);
static inline bool ta_private_identifier(ta_token token)
{
    return token.kind == TA_WORD && token.text.length > 1 && token.text.data[0] == '#';
}
bool ta_inventory_closures(ta_compilation *compilation, ta_program *program);
uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name);
ta_binding *ta_local(ta_body *body, ta_bytes name);
ta_binding *ta_resolve_value(ta_reader *r, ta_body *body, ta_bytes name, ta_binding *location);
ta_binding *ta_session_binding(const ta_reader *r, ta_bytes name, ta_binding *location);
bool ta_is_new_target(const ta_token *tokens, uint32_t i, uint32_t end);
bool ta_uses_frame_binding(const ta_program *program, const ta_function *source, unsigned kinds);
bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name);
bool ta_captured(const ta_body *body, ta_bytes name);

/* lower-protocol.c: fixed sequences the drivers repeat, which the IR declares as fragments too
 * (spec/tinyscript.xml, /tinyscript/ir/fragment; tests/ir.c compares them). */
typedef struct { uint32_t receiver, method, argument; uint8_t type; } ta_protocol_call;
void ta_dispatch_one(ta_body *body, ta_protocol_call call);
void ta_search_method(ta_body *body, uint32_t pattern);
void ta_value_is_native(ta_body *body, unsigned id);
void ta_nullish_local(ta_body *body, uint32_t slot);

/* lower-operator.c */
void ta_index_instruction(ta_writer *writer, uint8_t opcode, uint32_t index);
void ta_integer(ta_writer *writer, uint32_t number);
void ta_call_intrinsic(ta_body *body, uint32_t intrinsic);
void ta_call_definition(ta_body *body, uint32_t function);
/* The same calls without the throw-site mark, which the IR writes from its node (src/ir.c). */
void ta_intrinsic_call(ta_body *body, uint32_t intrinsic);
void ta_definition_call(ta_body *body, uint32_t function);
void ta_mark_token(ta_body *body, uint32_t token);
bool ta_binary(ta_token token, ta_operator *operator);
uint8_t ta_bigint_operation_code(ta_body *body, uint8_t opcode);
void ta_load(ta_writer *writer, uint8_t opcode);
void ta_box_value(ta_body *body, uint8_t type);
bool ta_insert_conversion(ta_body *body, size_t position, size_t end);
bool ta_box_prior_arm(ta_body *body, size_t position, uint8_t type);
bool ta_bitwise_operator(uint8_t opcode);
uint8_t ta_emit_bits(ta_body *body, uint8_t opcode, uint8_t left, uint8_t right, size_t right_start);
bool ta_truth(ta_reader *reader, ta_body *body, uint8_t input);
uint32_t ta_scratch_slot(ta_body *body, uint8_t type);
bool ta_start_logical(ta_reader *reader, ta_body *body, ta_operator *operator);
ta_emission_mark ta_mark_emission(const ta_body *body);
bool ta_nullish_condition(ta_reader *reader, ta_body *body, uint32_t *saved);
bool ta_start_nullish(ta_reader *reader, ta_body *body, ta_operator *operator);
void ta_restore_emission(ta_body *body, const ta_emission_mark *mark);
void ta_emit_type_name(ta_writer *writer, unsigned name);
bool ta_super_reflect(ta_reader *r, ta_body *body, bool write, bool keep_reference);
void ta_compound_value(ta_body *body, uint8_t opcode);
bool ta_reduce(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_flush(ta_reader *reader, ta_body *body, ta_expression *expression);
void ta_number_constant(ta_writer *writer, double value);
bool ta_number_member(ta_reader *reader, ta_body *body, ta_expression *expression);
void ta_emit_box_object(ta_body *body, uint8_t input, uint8_t mode);
bool ta_object_conversion(ta_reader *reader, ta_body *body, ta_expression *expr, uint8_t mode);
bool ta_pending_construct(const ta_expression *expr);

/* lower-expression.c */
int ta_global_type(ta_token name);
bool ta_throw_error(ta_reader *reader, ta_body *body, uint32_t kind, ta_bytes message);
void ta_environment_op(ta_body *body, uint32_t name, uint32_t operation);
void ta_global_has(ta_body *body, uint32_t name);
bool ta_require_reference(ta_reader *reader, ta_body *body, ta_token name);
bool ta_global_update_target(ta_reader *reader, ta_body *body, ta_token name, ta_binding *out);
bool ta_update_token(ta_token token);
bool ta_widen_binding(ta_reader *reader, ta_body *body, const ta_binding *binding, const char *reason);
void ta_check_initialized(ta_body *body, uint32_t flag);
void ta_get_binding(ta_body *body, const ta_binding *b);
void ta_set_binding(ta_body *body, const ta_binding *b);
bool ta_update_local(ta_reader *reader, ta_body *body, const ta_binding *binding, uint8_t opcode,
                            ta_update_result result);
uint8_t ta_compile_expression(ta_reader *reader, ta_body *body);
bool ta_template_sites(ta_compilation *compilation, ta_program *program);

/* lower-builtin.c */
bool ta_read_builtin(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_lowered_builtin(const ta_reader *reader);
/* The arguments of a guarded static call, spilled to locals, and its guard (ta_operator.static_guard). */
typedef struct {
    const uint16_t *slots;
    uint32_t count;
    uint32_t guard;
} ta_static_arguments;
void ta_static_fallback(ta_body *body, ta_static_arguments arguments);
bool ta_math_argument(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_builtin_member(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_builtin_member_known(uint8_t receiver, ta_token member);
int ta_collection_arity(uint32_t method);
bool ta_collection_argument(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_number_argument(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_conversion_argument(ta_reader *reader, ta_writer *writer, ta_expression *expression);
bool ta_convert_value(ta_reader *reader, ta_body *body, const ta_operator *call);
void ta_call_argument(ta_body *body, ta_expression *expr, const ta_operator *call);
bool ta_object_argument(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_ignored_argument(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_array_argument(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_argument_locals(ta_reader *reader, ta_body *body, uint32_t count);
bool ta_finish_math(ta_reader *reader, ta_body *body, const ta_operator *call, unsigned argc);
bool ta_finish_array_call(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_call_concat(ta_reader *reader, ta_body *body, uint32_t argc);
bool ta_call_checked_builtin(ta_reader *reader, ta_body *body, ta_operator call);
bool ta_call_visitor(ta_reader *reader, ta_body *body, ta_operator call, uint32_t argc);
bool ta_call_json(ta_reader *reader, ta_body *body, ta_operator call);
uint32_t ta_json_route(const ta_tokens *source, uint32_t position, bool stringify);

/* lower-call.c */
bool ta_leaf_expression(const ta_function *function);
ta_inline_exit ta_inline_branch_body(const ta_function *function, uint32_t first_writable);
void ta_loop_iterator_value(ta_body *body, uint32_t cursor, uint32_t value);
bool ta_close_expression(ta_reader *reader, ta_body *body, ta_expression *expression);

/* lower-literal.c */
bool ta_emit_matcher(ta_reader *reader, ta_body *body, const ta_regex_table *table, bool cli);
bool ta_match_argument(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_emit_bigint(ta_reader *reader, ta_body *body, ta_bytes literal);
bool ta_intern_string(ta_reader *reader, ta_body *body, ta_token literal, uint32_t *offset, ta_bytes *decoded_units);
bool ta_regex_literal(ta_bytes literal, ta_regex_request *request);
ta_compiled_pattern *ta_pattern_at(const ta_program *program, ta_regex_request request);
bool ta_collect_regexes(ta_compilation *compilation, ta_program *program);
bool ta_collect_namespaces(ta_compilation *compilation, ta_program *program);
const ta_namespace_plan *ta_namespace_plan_of(const ta_program *program, uint32_t module);
bool ta_emit_string(ta_reader *reader, ta_body *body, ta_token literal);
bool ta_duplicate_receiver(ta_reader *reader, ta_body *body);
bool ta_read_for_write(ta_reader *reader, ta_body *body);
uint8_t ta_assignment_value(ta_reader *reader, ta_body *body);
/* An Expression where the grammar takes one, not an AssignmentExpression: the comma operator's
 * operands left to right, each value but the last discarded (ECMA-262 13.16). */
uint8_t ta_compile_sequence(ta_reader *reader, ta_body *body);
bool ta_member_update(ta_reader *reader, ta_body *body, ta_member_update_operation operation);
bool ta_update_operation(ta_reader *reader, ta_expression *expr, ta_member_update_operation *out);
bool ta_array_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr);
uint8_t ta_accessor_prefix(ta_reader *r);
bool ta_check_accessor(ta_reader *r, const ta_body *body, uint8_t accessor);
unsigned ta_literal_layout(ta_reader *reader, ta_body *body, uint32_t *descriptor);
bool ta_literal_name(ta_reader *reader, ta_body *body, ta_expression *expr);
bool ta_literal_delimiter(ta_reader *reader, ta_body *body, ta_expression *expr);

/* lower-class.c */
unsigned ta_math_method(ta_token name);
bool ta_class_runtime_name(ta_reader *r, ta_body *body, uint32_t start);
bool ta_class_start(ta_reader *r, ta_body *body, ta_expression *expr);
bool ta_initialize_fields(ta_reader *r, ta_body *body, const ta_class_field *fields, bool instance);
ta_operator *ta_delete_subject(const ta_reader *reader, ta_expression *expr, uint32_t count, uint32_t after);
uint32_t ta_delayed_call(const ta_reader *reader, const ta_expression *expr, uint32_t count, uint32_t after);
bool ta_super_get(ta_reader *r, ta_body *body, ta_expression *expr);
const ta_lexical *ta_nonarrow_scope(const ta_body *body);
bool ta_class_method(ta_reader *r, ta_body *body, ta_operator *marker);
bool ta_class_element(ta_reader *r, ta_body *body, ta_expression *expr);

/* lower-declaration.c */
bool ta_store_cell_local(ta_reader *reader, ta_body *body, ta_binding *binding);
/* Moves a binding a closure captures into a new cell holding its value; nothing for any other. */
bool ta_cell_if_captured(ta_reader *reader, ta_body *body, ta_binding *binding);
bool ta_prepare_script(ta_reader *r, ta_body *body);
bool ta_hoist_vars(ta_reader *reader, ta_body *body, uint32_t parameter_base);
bool ta_var_statement(ta_reader *reader, ta_body *body);
bool ta_scope_bindings(ta_reader *reader, ta_body *body, bool switch_scope);
bool ta_scope_cells(ta_reader *reader, ta_body *body);
bool ta_declare(ta_reader *reader, ta_body *body, bool writable);

/* lower-statement.c */
bool ta_assignment_opcode(ta_token token, uint8_t *opcode);
bool ta_logical_opcode(uint8_t opcode);
bool ta_logical_test(ta_reader *reader, ta_body *body, uint8_t opcode);
bool ta_logical_write_start(ta_reader *reader, ta_body *body, ta_operator *write);
void ta_logical_write_end(ta_body *body, const ta_operator *write, uint8_t type);

/* Binding patterns (lower-pattern.c): a declaration's names, bound to the
 * parts of the value in source. */
enum { TA_PATTERN_LET, TA_PATTERN_CONST, TA_PATTERN_VAR, TA_PATTERN_MODULE, TA_PATTERN_ASSIGN };
/* scope: the first of body->bindings in the pattern's scope; a binding below it belongs to an
 * enclosing scope and is shadowed (a loop head's or a catch clause's names). */
typedef struct { uint32_t source; uint8_t kind; uint32_t scope; } ta_pattern_bind;
uint32_t ta_pattern_close(const ta_tokens *source, uint32_t open);
bool ta_pattern_head(ta_token token);
void ta_dynamic_constant(ta_writer *writer, uint8_t kind);
bool ta_bind_pattern(ta_reader *reader, ta_body *body, ta_pattern_bind bind);
bool ta_declare_pattern(ta_reader *reader, ta_body *body, uint8_t kind);
/* Whether the reader is at an assignment pattern: [ or { whose close is followed by =. */
bool ta_assignment_pattern_at(const ta_reader *reader);
/* An assignment whose target is a pattern (ECMA-262 13.15.5): the value is left on the stack. */
uint8_t ta_assign_pattern(ta_reader *reader, ta_body *body);
/* An iterator record's locals: the iterator, and its next or return method. */
typedef struct { uint32_t iterator, method; bool awaits; } ta_iterator_slots; /* awaits: a for await's (AsyncIteratorClose). */
bool ta_close_iterator(ta_reader *reader, ta_body *body, ta_iterator_slots slots);
void ta_await_value(ta_body *body);
/* A for-in or for-of head that is not a declaration: the value in source to its target. */
bool ta_assign_head(ta_reader *reader, ta_body *body, uint32_t source);
/* A spread element: [array, value] on the stack to [array], through the value's iterator. */
bool ta_spread_elements(ta_reader *reader, ta_body *body);
/* An array literal marker whose function is one of these collects the arguments of a
 * spread call or new (lower-call.c). */
enum { TA_SPREAD_ARGUMENT_LIST = 1, TA_SPREAD_CONSTRUCT_LIST };
bool ta_spread_arguments(const ta_reader *reader);
bool ta_spread_call(ta_reader *reader, ta_body *body, ta_expression *expression);
bool ta_pattern_binds(const ta_tokens *source, uint32_t open, ta_bytes name);
bool ta_parameter_target(ta_reader *reader, ta_function *function, uint32_t index);
bool ta_parameter_initializer(ta_reader *reader, ta_function *function, uint32_t index);
bool ta_plain_parameters(const ta_function *function);
uint32_t ta_parameter_length(const ta_function *function);
bool ta_parameter_prologue(ta_reader *reader, ta_body *body, const ta_function *source);
bool ta_mark_arguments(ta_program *program);
void ta_dispatch_no_arguments(ta_body *body, uint32_t receiver, uint32_t method);
void ta_read_protocol_property(ta_body *body, uint32_t receiver, uint64_t key);
void ta_generator_completion(ta_body *body);
bool ta_ordinary_return(ta_reader *reader, ta_body *body, uint8_t type);
bool ta_return_value(ta_reader *reader, ta_body *body, uint8_t type);
bool ta_simple_statement(ta_reader *reader, ta_body *body);
bool ta_module_start(const ta_body *body);
uint32_t ta_module_steps(const ta_program *program);
ta_binding *ta_var_target(ta_reader *reader, ta_body *body, ta_binding *location);
bool ta_module_statement(ta_reader *reader, ta_body *body);
void ta_empty_block(ta_writer *writer, uint8_t opcode);
void ta_open_label(ta_body *body, uint8_t opcode);
void ta_close_label(ta_body *body);
bool ta_exit_loop(ta_reader *reader, ta_body *body, ta_loop_exit exit);
ta_loop *ta_unlabelled_target(ta_body *body, bool stop);
/* Whether a source is a Script (its top level a global environment), not a module. */
bool ta_script_source(const ta_program *program, uint32_t source);
bool ta_forward_loop_exits(ta_reader *reader, ta_body *body, const ta_cleanup *cleanup);
bool ta_condition(ta_reader *reader, ta_body *body);

/* lower-control.c */
bool ta_compile_body(ta_reader *reader, ta_body *body);

/* lower-function.c */
bool ta_emit_closure(ta_reader *reader, ta_body *body, uint32_t id);
void ta_prepare_worker(ta_compilation *compilation, ta_program *p, uint32_t factory);
void ta_version_intrinsic_kernel(ta_reader *reader, ta_body *generic, size_t start);
ta_function *ta_generic_entry(ta_program *program, uint32_t parameters);
bool ta_describe_callable(ta_reader *reader, ta_body *body, const ta_function *source, ta_function *entry);
uint32_t ta_frame_local(ta_function *fn, uint8_t type);
/* A frame local that lives until the statement taking it ends, when ta_statements releases it
 * for the next temporary of its type (d-frame-locals). Its caller writes it before reading it:
 * a reused slot holds an earlier statement's value. */
uint32_t ta_temporary_local(ta_body *body, uint8_t type);
/* count temporaries in consecutive slots, of types[0] onwards: the first slot, or UINT32_MAX. */
uint32_t ta_temporary_run(ta_body *body, const uint8_t *types, uint32_t count);
/* Releases the temporaries taken after the first count; ta_keep_local exempts one a binding took. */
void ta_release_temporaries(ta_body *body, uint32_t count);
void ta_keep_local(ta_body *body, uint32_t slot);

/* lower-protocol.c */
bool ta_build_descriptor_driver(ta_program *program);
bool ta_build_own_value_driver(ta_program *program);
bool ta_build_iterable_driver(ta_program *program);
bool ta_build_coercion_driver(ta_compilation *compilation, ta_program *program);
struct ta_tree_unit;
/* The generic entries: each addressed definition's, lowered from the tree when it covers one
 * (lower-tree.h), else by the token compiler. */
bool ta_build_dispatch(ta_compilation *compilation, const struct ta_tree_unit *unit, ta_program *program);
/* lower-tree.h: compiles the function from its tree when it covers it (also declared there). */
bool ta_tree_function(const struct ta_tree_unit *unit, ta_reader *reader, ta_body *body);
bool ta_build_visitors(ta_compilation *compilation, ta_program *p,
                              ta_tinyscript_compiler *scanner, uint32_t source);

#endif
