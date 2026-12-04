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

typedef struct {
    uint32_t source;
    uint32_t target;
    ta_bytes original;
    ta_bytes name;
} ta_import;

typedef struct ta_call_site {
    struct ta_call_site *previous;
    uint8_t *operand;
    uint32_t function;
} ta_call_site;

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
} ta_class_field;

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
} ta_module_step;

typedef struct ta_dependency {
    struct ta_dependency *next;
    uint32_t source;
} ta_dependency;

typedef struct {
    ta_module_step *first, *last;
    ta_dependency *dependency, *last_dependency;
} ta_module_plan;

typedef struct ta_compiled_pattern {
    struct ta_compiled_pattern *next;
    ta_bytes source; /* UTF-8 bytes for compilation and duplicate detection. */
    uint32_t spelling, descriptor;
    bool fold, string_argument;
} ta_compiled_pattern;

typedef struct {
    ta_module_binding *bindings, *last_binding;
    ta_module_plan *plans;
    uint32_t binding_count, flag_count, start_function;
    bool evaluate_modules, script_entries, regex_objects, needs_descriptors;
    ta_compiled_pattern *patterns;
    ta_function functions[TA_MAX_FUNCTIONS];
    uint8_t assumed_results[TA_MAX_FUNCTIONS];
    ta_import imports[TA_MAX_FUNCTIONS];
    ta_tokens *sources;
    uint32_t function_count;
    uint32_t definitions, closure_count, array_visitor, species_result;
    bool dynamic_visitors;
    ta_lexical *closures[TA_MAX_FUNCTIONS];
    ta_private_worker *workers[TA_MAX_FUNCTIONS];
    uint32_t import_count;
    uint32_t modules[TA_MAX_FUNCTIONS];
    bool wanted[TA_MAX_FUNCTIONS];
    uint32_t module_count;
    bool input_memory;
    bool export_memory;
    bool exception_tag;
    uint16_t intrinsics[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint16_t intrinsic_slots[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    uint32_t intrinsic_count;
    ta_call_site *calls;
    bool addressed[TA_MAX_FUNCTIONS];
    uint32_t table_functions[TA_MAX_FUNCTIONS + TA_FIRST_GUEST_SLOT];
    uint32_t table_count;
    uint32_t arity;
    uint32_t dispatch, construct, definition_driver, own_value_driver, iterable_driver;
    uint16_t coercions[TA_ALL_INTRINSICS];
    ta_arena *scratch;
    uint32_t literal_offsets[256]; /* One-based offsets of interned UTF-16 records. */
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
    const ta_token *shape;
    const ta_tinyscript_record_layout *host_layout;
} ta_binding;

typedef struct ta_cleanup {
    struct ta_cleanup *parent;
    uint32_t label;
    uint32_t value;
    uint32_t kind;
    uint32_t return_slot; /* One-based, allocated only for a value returned through finally. */
    bool returns;
    bool breaks;
    bool continues;
} ta_cleanup;

typedef struct ta_loop {
    struct ta_loop *parent;
    uint32_t stop;
    uint32_t next;
    bool breaks;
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
    uint8_t argument_slots[TA_MAX_LOCALS];
    uint32_t argument_slot_count;
    ta_binding bindings[TA_MAX_LOCALS];
    uint32_t binding_count;
    bool saw_return;
    bool widen_result, widen_local;
    bool private_disabled, retry_private;
    bool original_intrinsics, effectful;
    bool library;
    uint32_t reducer; /* One-based proven scalar callback for the linked library body. */
    ta_bytes initializing;
    ta_program *program;
    ta_writer writer;
} ta_body;

enum { TA_FRAME_TARGET = 1, TA_FRAME_SUPER_CALL = 2, TA_FRAME_SUPER_PROPERTY = 4 };
extern const uint8_t ta_host_source[];


/* reader.c */
ta_token ta_peek(const ta_reader *reader);
bool ta_is(ta_token token, const char *spelling);
bool ta_take(ta_reader *reader, const char *spelling);
bool ta_error(ta_reader *reader, const char *message);
bool ta_expect(ta_reader *reader, const char *spelling);
bool ta_identifier(ta_reader *reader, ta_bytes *name);
bool ta_collection_types(ta_reader *reader, bool map);
const ta_ts_declaration *ta_type_name_lookup(const ta_tokens *source, const ta_token *type, bool *ambiguous);
void ta_skip_type_span(ta_reader *reader, unsigned kind);
uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset);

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
bool ta_imports(ta_reader *reader, ta_program *program);
uint32_t ta_find_function(const ta_program *program, uint32_t source, ta_bytes name);
bool ta_bigint_token(ta_token token);
const ta_module_binding *ta_own_binding(const ta_program *p, uint32_t source, ta_bytes name);
const ta_module_binding *ta_module_name(const ta_program *p, uint32_t source, ta_bytes name);
bool ta_add_module_step(ta_reader *r, ta_program *p, const ta_module_binding *binding,
                               uint32_t begin, uint32_t end);
bool ta_module_declaration(ta_reader *r, ta_program *p, bool writable, bool exported, bool hoisted);

/* binding.c */
bool ta_inventory(ta_compilation *compilation, ta_program *program,
                         ta_tinyscript_compiler *scanner);
bool ta_class_named_key(ta_token token, const char *name);
bool ta_inventory_closures(ta_compilation *compilation, ta_program *program);
uint32_t ta_callable(const ta_program *program, uint32_t source, ta_bytes name);
ta_binding *ta_local(ta_body *body, ta_bytes name);
ta_binding *ta_resolve_value(ta_reader *r, ta_body *body, ta_bytes name, ta_binding *location);
bool ta_is_new_target(const ta_token *tokens, uint32_t i, uint32_t end);
bool ta_uses_frame_binding(const ta_program *program, const ta_function *source, unsigned kinds);
bool ta_lexical_uses(const ta_program *program, const ta_lexical *fn, ta_bytes name);
bool ta_captured(const ta_body *body, ta_bytes name);

#endif
