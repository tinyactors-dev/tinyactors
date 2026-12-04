/* Private runtime interface: prepared modules, invocations and frames, the helpers the interpreter
 * inlines, and the functions runtime modules share. */
#ifndef TA_TINYSCRIPT_RUNTIME_H
#define TA_TINYSCRIPT_RUNTIME_H

#include "scalar.h"
#include "internal.h"
#include "instructions.inc"
#include "wire.h"
#include "bigint.h"
#include "heap.h"
#include "number.h"
#include "json.h"

enum {
    TA_MAX_TYPES = TA_MAX_FUNCTIONS + TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + 2,
    TA_CONTROL_DEPTH = 256,
    TA_VALUE_DEPTH = 4096,
    TA_FRAME_DEPTH = 128,
    TA_REGION_OPERATIONS = 8,
    TA_REGION_INSTRUCTIONS = 24,
};
static const uint32_t TA_NO_TARGET = UINT32_MAX;
static const uint32_t TA_TABLE_TARGET = UINT32_MAX - 1;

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
    bool starts_empty;
    bool block_entry;
    bool trims_stack;
    bool carries_value;
    bool packs_word;
    uint8_t register_opcode; /* A value operation supplied by an image import. */
} ta_instruction;

enum {
    TA_REG_REMAINDER = 224, TA_REG_BOX_NUMBER, TA_REG_DEFAULT, TA_REG_TO_NUMBER, TA_REG_ARRAY_READ, TA_REG_ARRAY_WRITE, TA_REG_MAP_GET, TA_REG_MAP_HAS, TA_REG_ITER_STEP, TA_REG_FIELD_READ, TA_REG_VALUE_FIELD_READ, TA_REG_SELECT, TA_REG_CASE_INDEX, TA_REG_ARRAY_NUMBER, TA_REG_TO_INT32, TA_REG_LOOKUP_RETURN, TA_REG_INTRINSIC_BINDING, TA_REG_CALL_UNARY, TA_REG_VALUE_ADD
};
typedef struct { double constant; uint32_t index; uint8_t kind; } ta_operand_reference;
typedef struct { ta_operand_reference left; ta_operand_reference right; uint8_t opcode; ta_operand_reference third; } ta_numeric_operation;
typedef struct { uint8_t opcode, left, right, destination; } ta_register_op;

enum { TA_BLOCK_OPERATIONS = 48, TA_BLOCK_INSTRUCTIONS = 128 };

typedef struct {
    uint32_t next;
    uint32_t taken;
    uint32_t cost;
    uint8_t condition;
    uint8_t count;
    bool branch_on_zero;
    bool extended;
    uint8_t write_operand;
    ta_register_op operations[];
} ta_numeric_block;

/* Protected ranges and branch destinations are resolved at image preparation. */
typedef struct { uint32_t opening, tag, target, base; } ta_handler;
typedef struct {
    const ta_type *type;
    ta_handler *handlers;
    uint32_t handler_count;
    uint32_t coercion; /* One-based, signature-checked WASM adapter for this import. */
    uint32_t return_table; /* PC of a verified constant-return br_table, or zero. */
    const uint8_t *source_signature; /* result followed by parameter types */
    ta_bytes name;
    uint32_t name_offset;
    uint8_t callable_kind, source_arity;
    ta_instruction *instructions;
    uint32_t count;
    uint32_t local_count;
    const ta_numeric_block **blocks;
    const double *constants;
    uint32_t constant_count;
    uint8_t local_types[TA_MAX_LOCALS];
} ta_prepared_function;

/* Tables in an image contain only immutable function references. A zero slot is null. */
typedef struct { uint32_t *slots; uint32_t length; } ta_funcref_table;

typedef struct { uint32_t offset; ta_bytes bytes; } ta_data_segment;

typedef struct {
    ta_binary64 initial;
    uint32_t slot; /* One-based realm slot for mutable globals. */
    uint8_t type;
} ta_global;

struct ta_tinyscript_module {
    ta_global *globals;
    uint32_t global_count, mutable_globals;
    ta_funcref_table *tables;
    uint32_t table_count;
    ta_type *types;
    ta_prepared_function functions[TA_MAX_TYPES];
    ta_bytes data;
    const ta_type **tags;
    uint32_t tag_count, exception_tag; /* Exported JS tag, one-based. */
    uint32_t start_function; /* One-based, defined () -> (). */
    uint32_t type_count;
    uint32_t function_count;
    uint32_t pages, maximum_pages;
    const ta_data_segment *segments;
    uint32_t segment_count;
    bool memory_writable;
    uint32_t import_count;
    uint8_t imports[TA_ALL_INTRINSICS + TA_LITERAL_FIELDS];
    ta_bytes abi_records, callable_records, source_records, layout_records, coercion_records;
    const ta_record_shape **literal_layouts;
    uint32_t layout_count;
    uint32_t array_visitor;
    ta_bytes *source_text; /* Sparse by guest slot, present only in debug images. */
    uint32_t dispatch, definition_driver, own_value_driver, iterable_driver;
    bool explicit_abi;
    bool scalar_abi;
    bool input_memory;
    bool memory_exported;
    bool memory_declared;
};

typedef struct {
    const ta_prepared_function *function;
    uint32_t position;
    uint32_t value_base;
    bool truth_result; /* Return conversion for bound target @@hasInstance. */
    bool return_saved; /* A setter returns the assignment value saved below its frame. */
    ta_binary64 locals[TA_MAX_LOCALS];
} ta_frame;

/* A cached data property can only change on a write or prototype change.
 * Keep both hits and misses per invocation; clear them on either mutation. */
static const uint8_t ta_proto_name[] = "_\0_\0p\0r\0o\0t\0o\0_\0_";
enum { TA_MATH_NAME_REFERENCE = TA_ERROR_NAME_REFERENCE + TA_ERROR_COUNT };
static const struct { uint8_t length; uint8_t units[24]; } ta_field_names[] = {
    {12, "l\0e\0n\0g\0t\0h"}, {8, "n\0a\0m\0e"}, {10, "v\0a\0l\0u\0e"}, {8, "d\0o\0n\0e"},
    {14, "m\0e\0s\0s\0a\0g\0e"}, {10, "c\0a\0u\0s\0e"}, {20, "g\0l\0o\0b\0a\0l\0T\0h\0i\0s"},
    {18, "p\0r\0o\0t\0o\0t\0y\0p\0e"}, {22, "c\0o\0n\0s\0t\0r\0u\0c\0t\0o\0r"},
    {8, "M\0a\0t\0h"},
    {18, "l\0a\0s\0t\0I\0n\0d\0e\0x"}, {12, "s\0o\0u\0r\0c\0e"}, {10, "f\0l\0a\0g\0s"}, {8, "(\0?\0:\0)"},
    {16, "w\0r\0i\0t\0a\0b\0l\0e"}, {20, "e\0n\0u\0m\0e\0r\0a\0b\0l\0e"}, {24, "c\0o\0n\0f\0i\0g\0u\0r\0a\0b\0l\0e"}, {6, "g\0e\0t"}, {6, "s\0e\0t"},
    {10, "e\0r\0r\0o\0r"}, {20, "s\0u\0p\0p\0r\0e\0s\0s\0e\0d"},
    {12, "e\0r\0r\0o\0r\0s"}, {8, "n\0e\0x\0t"},
};
typedef struct { uint32_t object; int32_t name; uint64_t value; } ta_field_read;
enum { TA_FIELD_CACHE_SIZE = 8 };

struct ta_tinyscript_invocation {
    const ta_tinyscript_module *module;
    ta_binary64 *globals;
    ta_binary64 *slots;
    uint32_t slot_count;
    uint64_t result_bits;
    ta_tinyscript_outcome effect;
    uint8_t result_type;
    uint32_t frame_count;
    uint32_t value_count;
    uint32_t status;
    uint64_t next_request;
    ta_bytes input;
    ta_wire_join cli_arguments;
    ta_buffer host_packet, host_scratch;
    ta_arena managed;
    uint8_t *workspace_end;
    uint32_t pages;
    size_t collect_below;
    ta_object *objects;
    uint32_t object_count, free_head, kept_head;
    bool host_globals, has_read_only_fields, has_guest_accessors;
    bool importing_data;
    bool started;
    uint32_t initializing; /* Frame depth of the active or failed module start. */
    ta_ordered_table *symbols;
    ta_record *root;
    uint32_t global_object;
    uint32_t math_object;
    uint32_t array_prototype, iterator_base, iterator_species[4];
    uint32_t constructor_properties[TA_CTOR_COUNT];
    bool native_nonextensible[TA_NATIVE_COUNT];
    uint32_t function_registry, function_prototype;
    uint32_t script_environment;
    uint32_t number_prototype, bigint_prototype, string_prototype, boolean_prototype, symbol_prototype;
    uint32_t regexp_prototype;
    uint32_t error_prototypes[TA_ERROR_COUNT];
    uint32_t pending_intrinsic;
    bool effect_truth_result;
    uint32_t resume_kind;
    unsigned pending_error;
    const char *error_message;
    uint32_t iterator_result_layout; /* Weak; invalidated when collecting. */
    uint32_t layout_buckets[TA_LAYOUT_BUCKETS]; /* Weak links, rebuilt from live layouts after GC. */
    bool has_layouts;
    /* The workspace after this header is initialized by live range or cache sentinel. */
    ta_frame frames[TA_FRAME_DEPTH];
    ta_binary64 values[TA_VALUE_DEPTH];
    ta_field_read fields[TA_FIELD_CACHE_SIZE];
    /* Shape descriptors are immutable. Reuse an own slot across instances;
     * writes change its value and compaction invalidates recycled layout IDs. */
    struct { uint32_t layout, slot; int32_t name; } layout_fields[TA_FIELD_CACHE_SIZE];
    struct { int32_t name; ta_key key; } image_keys[32];
};

typedef struct {
    ta_bytes units;
    ta_buffer *storage;
    uint8_t single[4];
} ta_string_view;

typedef struct { uint8_t owner; const ta_key *key; } ta_property_reference;

enum { TA_REGEX_SOURCE_GETTER = 1, TA_REGEX_FLAGS_GETTER };

/* Return through the compiler's ordinary WASM dispatcher. The receiver and
 * the assignment result survive suspension and collection in live VM lanes. */
typedef struct { ta_binary64 receiver, target, argument, result; bool setter; } ta_accessor_call;

/* OwnPropertyKeys visits integer indices numerically, the remaining strings
 * in creation order, then symbols in creation order. The order buffer is the
 * destination array itself, so there is no second key list to allocate. */
typedef struct {
    const ta_ordered_table *table;
    const ta_record *compact;
    ta_string_view string;
    uint32_t slots, named, indices;
    ta_map_pair fixed[TA_INLINE_FIELDS];
} ta_own_source;

enum { TA_SKIP_KEY, TA_INDEX_KEY, TA_TEXT_KEY, TA_SYMBOL_KEY };

typedef struct { uint64_t *slots; uint32_t count, consecutive; } ta_property_order;

typedef enum { TA_PROPERTY_INVALID, TA_PROPERTY_ABSENT, TA_PROPERTY_HIDDEN, TA_PROPERTY_ENUMERABLE } ta_own_attributes;

typedef struct { bool read_only, permanent; } ta_property_flags;

typedef struct { ta_binary64 receiver, name; } ta_property_query;

typedef struct { const ta_binary64 *values; uint32_t count; } ta_native_arguments;

typedef struct { unsigned fields; ta_binary64 values[TA_DESC_COUNT]; } ta_descriptor_input;

typedef struct { ta_own_source own; ta_property_order order; } ta_json_object_members;


/* wasm.c */
uint8_t ta_byte(ta_input *input);
uint32_t ta_unsigned(ta_input *input);
ta_bytes ta_slice(ta_input *input, size_t count);
ta_bytes ta_read_name(ta_input *input);

/* interpreter.c */
bool ta_start_frame(ta_tinyscript_invocation *invocation, const ta_prepared_function *function);
bool ta_enter_export(ta_tinyscript_invocation *state, const ta_prepared_function *fn);
const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name);
bool ta_grow_memory(ta_tinyscript_invocation *state, uint32_t delta);
void ta_linear_copy(ta_tinyscript_invocation *state, uint64_t address, ta_bytes data);
bool ta_effect(ta_tinyscript_invocation *invocation, uint32_t intrinsic);
double ta_extremum(uint8_t opcode, double left, double right);
double ta_integer_value(uint32_t bits);
uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right);
uint32_t ta_integer_count(uint8_t opcode, uint32_t bits);

/* prepare.c */
uint32_t ta_return_table(const ta_prepared_function *fn);
void ta_prepare_regions(ta_prepared_function *fn, ta_arena *arena);
bool ta_bind_source_text(ta_tinyscript_module *module, ta_arena *arena);
bool ta_finish_abi(ta_tinyscript_module *module);
bool ta_prepare_layouts(ta_tinyscript_module *module, ta_arena *arena);

/* realm.c */
ta_tinyscript_status ta_import_concrete_value(ta_tinyscript_invocation *state, uint8_t expected,
                                            const ta_tinyscript_value *value);
ta_tinyscript_status ta_export_cbor(ta_tinyscript_invocation *realm, ta_binary64 value,
                                           ta_buffer *output, ta_buffer scratch);
bool ta_collect_paused(ta_tinyscript_invocation *state, ta_buffer scratch, ta_tinyscript_collection *result);

/* object.c */
bool ta_managed_store(ta_tinyscript_invocation *invocation, const ta_bigint *value);
bool ta_string_view_at(const ta_tinyscript_invocation *invocation, double reference, ta_string_view *view);
uint32_t ta_shape_find(const ta_record_shape *shape, const ta_key *key);
uint32_t ta_layout_bucket(uint32_t parent, uint32_t name);
const ta_record_shape *ta_extend_shape(ta_tinyscript_invocation *state, const ta_record_shape *parent,
                                              const ta_key *key);
bool ta_text_index(ta_bytes units, const ta_key *key);
ta_binary64 ta_unit_value(ta_bytes units, size_t index);
const ta_key *ta_own_key(const ta_record *record, const ta_key *key);
bool ta_record_own(const ta_record *r, const ta_key *key, uint64_t *value);
bool ta_record_store(ta_record *r, const ta_map_pair *pair, ta_arena *arena, bool define);
bool ta_put_data_field(ta_tinyscript_invocation *state, ta_record *record, const ta_map_pair *pair);
ta_binary64 ta_function_proto_ref(void);
ta_binary64 ta_parent_ref(const ta_tinyscript_invocation *state, ta_binary64 object);
bool ta_array_own(const ta_array *array, const ta_key *key, uint64_t *value);
bool ta_chain_lookup(const ta_tinyscript_invocation *state, ta_binary64 object,
                            const ta_key *key, uint64_t *value, ta_binary64 *holder);
bool ta_array_lookup(const ta_tinyscript_invocation *state, const ta_array *array, const ta_key *key, uint64_t *value);
uint64_t ta_array_element(const ta_tinyscript_invocation *state, const ta_array *array, double index);
bool ta_array_index(const ta_key *key);
bool ta_array_put(ta_tinyscript_invocation *state, ta_array *array, const ta_map_pair *pair);
bool ta_array_resize(ta_array *array, uint32_t requested);
bool ta_array_length_number(double value);
bool ta_array_set_length(ta_tinyscript_invocation *state, ta_array *array, double value);
void ta_string_key_units(ta_key *key, ta_bytes units);
bool ta_make_key(const ta_tinyscript_invocation *state, ta_key *key);
ta_key ta_protocol_key(int id);
bool ta_is_native_name(const ta_key *key, unsigned id);
ta_key ta_fixed_attributes(int32_t reference, bool writable, bool configurable);
bool ta_new_record(ta_tinyscript_invocation *state, ta_record *proto, const ta_map_pair *first);
bool ta_new_boxed_record(ta_tinyscript_invocation *state, ta_record *proto, ta_binary64 primitive);
bool ta_ensure_root(ta_tinyscript_invocation *state);
bool ta_construct_literal(ta_tinyscript_invocation *state, unsigned count);
bool ta_literal_operation(ta_tinyscript_invocation *state, uint32_t intrinsic);

/* property.c */
bool ta_compute_property_key(ta_tinyscript_invocation *state, ta_binary64 value, ta_key *key);
bool ta_ancestor(const ta_tinyscript_invocation *state, ta_binary64 target, ta_binary64 current);
bool ta_prepare_parent_change(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent);
const char *ta_try_change_parent(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent);
bool ta_change_parent(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent);
uint64_t *ta_guarded_own_slot(ta_record *record, uint32_t slot, int32_t name, bool write);
bool ta_accessor_pair(const ta_tinyscript_invocation *state, uint64_t raw, ta_accessor_descriptor *out);
bool ta_enter_accessor(ta_tinyscript_invocation *state, const ta_accessor_call *call);
bool ta_call_unary(ta_tinyscript_invocation *state);
bool ta_set_plan(ta_tinyscript_invocation *state, ta_accessor_call *call, ta_binary64 receiver,
                        ta_binary64 setter, ta_binary64 argument, ta_binary64 outcome);
bool ta_complete_access(ta_tinyscript_invocation *state, const ta_accessor_call *call);
bool ta_read_getter(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t *bits);
bool ta_read_field(ta_tinyscript_invocation *state, ta_field_read *read);
unsigned ta_member_function(const ta_tinyscript_invocation *state, uint8_t kind, const ta_key *key);
bool ta_inherited_method(const ta_tinyscript_invocation *state, ta_property_reference field, ta_binary64 *value);
bool ta_array_prototype(ta_tinyscript_invocation *state);
bool ta_parent_of(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 *parent);
bool ta_builtin_override(ta_tinyscript_invocation *state);
bool ta_readonly_property(const ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key);
bool ta_property_access_plan(ta_tinyscript_invocation *state, uint32_t intrinsic,
                                    const ta_binary64 *actual, ta_accessor_call *call);
bool ta_vm_property_on(ta_tinyscript_invocation *state, uint32_t intrinsic, const ta_binary64 *actual);
bool ta_property_access(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_get_primitive_prototype(ta_tinyscript_invocation *state, uint8_t owner);

/* own-property.c */
bool ta_own_source_for(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_own_source *source);
ta_map_pair ta_own_slot(const ta_own_source *s, uint32_t slot);
bool ta_needs_own_visits(const ta_tinyscript_invocation *state, ta_binary64 source);
bool ta_object_spread(ta_tinyscript_invocation *state);
unsigned ta_own_group(const ta_key *key, uint32_t op);
bool ta_concat_item(ta_tinyscript_invocation *state);
bool ta_order_properties(ta_tinyscript_invocation *state, const ta_own_source *source, uint32_t op,
                                ta_property_order *order);
ta_map_pair ta_ordered_own_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i);
bool ta_enumerate(ta_tinyscript_invocation *state, uint32_t op);
bool ta_start_own_driver(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t destination, uint32_t keys, uint32_t op);
bool ta_visit_source_keys(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t op, uint32_t destination);
bool ta_begin_values(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t op, bool tagged, bool truth);
bool ta_begin_definitions(ta_tinyscript_invocation *state, ta_binary64 target, ta_binary64 descriptors, ta_binary64 result);
bool ta_collect_own_value(ta_tinyscript_invocation *state);
ta_own_attributes ta_own_attributes_of(const ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key, ta_property_flags *flags);
bool ta_remove_own_record(ta_tinyscript_invocation *state, ta_record *record, const ta_key *key);
bool ta_delete_own(ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key, bool *deleted);
bool ta_delete_property(ta_tinyscript_invocation *state, ta_property_query query, bool strict);
bool ta_own_test(ta_tinyscript_invocation *state, unsigned method, ta_property_query query);

/* value.c */
bool ta_value_test(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_boolean_result(ta_tinyscript_invocation *state);
bool ta_tagged_yield(const ta_tinyscript_invocation *state);
ta_binary64 ta_terminal_value(const ta_tinyscript_invocation *state);
const ta_binary64 *ta_boxed_primitive(const ta_tinyscript_invocation *state, ta_binary64 receiver);
bool ta_primitive_receiver(ta_tinyscript_invocation *state, ta_binary64 receiver, uint8_t expected,
                                  ta_binary64 *value);
bool ta_record_primitive(ta_tinyscript_invocation *state, const ta_record *record, ta_primitive_hint hint, ta_binary64 *result);
bool ta_write_object_tag(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_writer *writer);
bool ta_finish_string(ta_tinyscript_invocation *state, ta_buffer *storage, size_t before);
bool ta_value_string(ta_tinyscript_invocation *state, ta_binary64 value);
bool ta_numeric_type_error(ta_tinyscript_invocation *state, ta_binary64 value, const char *reason);
bool ta_value_convert(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_same_value(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right);
bool ta_binary_primitive(ta_tinyscript_invocation *state, ta_binary64 *value, ta_primitive_hint hint);
bool ta_to_numeric(ta_tinyscript_invocation *state, ta_binary64 *value);
bool ta_value_negate(ta_tinyscript_invocation *state);
bool ta_value_update(ta_tinyscript_invocation *state);
bool ta_loose_equal(ta_tinyscript_invocation *state);
bool ta_value_relational(ta_tinyscript_invocation *state);
bool ta_value_bits(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right, uint8_t opcode);
bool ta_value_arithmetic(ta_tinyscript_invocation *state);
bool ta_value_add(ta_tinyscript_invocation *state);

/* native.c */
bool ta_argument_length(ta_tinyscript_invocation *state, bool checked);
bool ta_call_native(ta_tinyscript_invocation *state, uint32_t width, bool counted, bool construct, bool has_receiver);

/* builtin-function.c */
uint32_t ta_function_target(const ta_tinyscript_invocation *state, double ref);
bool ta_closure_operation(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_make_bound(ta_tinyscript_invocation *state, ta_binary64 target, ta_native_arguments args);
ta_record *ta_cached_function_record(const ta_tinyscript_invocation *state, ta_binary64 function);
bool ta_install_home(ta_tinyscript_invocation *state, ta_binary64 method, ta_binary64 home);
bool ta_function_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver);
bool ta_require_constructor(ta_tinyscript_invocation *state, ta_binary64 callee);
bool ta_construct_receiver(ta_tinyscript_invocation *state, ta_binary64 callee, ta_binary64 new_target);
bool ta_invoke_native_constructor(ta_tinyscript_invocation *state, ta_binary64 new_target, ta_binary64 method,
                                         ta_native_arguments args);
bool ta_box_object(ta_tinyscript_invocation *state, ta_binary64 value, uint32_t mode);
bool ta_name_new_function(ta_tinyscript_invocation *state, ta_binary64 function, ta_binary64 key, uint32_t accessor);
bool ta_link_class(ta_tinyscript_invocation *state);
bool ta_super_constructor(ta_tinyscript_invocation *state);
bool ta_derived_receiver(ta_tinyscript_invocation *state, bool bind);
bool ta_register_class_field(ta_tinyscript_invocation *state);
bool ta_define_public_field(ta_tinyscript_invocation *state);
bool ta_define_class_method(ta_tinyscript_invocation *state);

/* builtin-array.c */
bool ta_array_number_span(ta_tinyscript_invocation *state);
bool ta_array_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_generic_array_iterator(ta_tinyscript_invocation *state, ta_binary64 receiver, uint32_t mode);
bool ta_array_from_arguments(ta_tinyscript_invocation *state, ta_native_arguments args, bool constructor);
bool ta_array_like_length(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t *length);
bool ta_array_like_index(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t index, uint64_t *out);
bool ta_array_copy_or_at(ta_tinyscript_invocation *state, unsigned id,
                                ta_binary64 receiver, ta_native_arguments args);
bool ta_array_search(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_native_arguments args);
bool ta_array_mutate(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                            ta_native_arguments args);

/* builtin-string.c */
bool ta_join_text_parts(ta_tinyscript_invocation *state, uint32_t first);
bool ta_string_codes(ta_tinyscript_invocation *state, ta_native_arguments args, bool points);
bool ta_string_concat_arguments(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_native_arguments args);
bool ta_require_number(ta_tinyscript_invocation *state, ta_binary64 value, double *out);
bool ta_apply_text_method(ta_tinyscript_invocation *invocation, uint32_t intrinsic);
bool ta_invoke_text_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                                  ta_binary64 first, ta_binary64 second);
bool ta_string_operation(ta_tinyscript_invocation *invocation, uint32_t intrinsic);

/* builtin-number.c */
bool ta_number_predicate(ta_binary64 value, uint32_t predicate);
bool ta_ascii_value(ta_tinyscript_invocation *state, ta_bytes ascii);
bool ta_radix_argument(ta_tinyscript_invocation *state, ta_binary64 arg, unsigned *out);
bool ta_number_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_binary64 arg);
bool ta_numeric_global(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 arg, ta_binary64 second);
bool ta_get_math_object(ta_tinyscript_invocation *state);
bool ta_math_original(ta_tinyscript_invocation *state);
bool ta_invoke_math_opcode(ta_tinyscript_invocation *state, uint8_t opcode, ta_native_arguments args);
bool ta_invoke_math_exact(ta_tinyscript_invocation *state, uint32_t method, ta_binary64 first, ta_binary64 second);

/* builtin-bigint.c */
bool ta_bigint_instruction(ta_tinyscript_invocation *invocation, uint32_t intrinsic);
bool ta_convert_bigint(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_bigint_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_binary64 arg);
bool ta_bigint_width(ta_tinyscript_invocation *state, bool signed_result);

/* builtin-collection.c */
bool ta_table_consume(ta_tinyscript_invocation *state, ta_ordered_table *table, ta_binary64 element);
bool ta_construct_table(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_identity_valid(const ta_tinyscript_invocation *state, uint8_t kind, double scalar);
bool ta_set_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_map_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_weak_ref_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_weak_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_invoke_collection_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                                        ta_binary64 first, ta_binary64 second);

/* builtin-iterator.c */
bool ta_string_iter_element(ta_tinyscript_invocation *state);
bool ta_iterator_make(ta_tinyscript_invocation *state);
bool ta_iterator_pair(ta_tinyscript_invocation *state, uint64_t key, uint64_t value);
unsigned ta_iterator_next_id(const ta_iterator *it);
bool ta_iterator_advance(ta_tinyscript_invocation *state, ta_iterator *it);
bool ta_iter_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic);
unsigned ta_iterator_family(const ta_iterator *it);
bool ta_iterator_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver);

/* builtin-object.c */
bool ta_borrowed_tag(ta_tinyscript_invocation *state, ta_binary64 receiver);
bool ta_prototype_test(ta_tinyscript_invocation *state, ta_binary64 parent, ta_binary64 candidate);
bool ta_instance_method(ta_tinyscript_invocation *state);
bool ta_ordinary_instance(ta_tinyscript_invocation *state);
bool ta_extensibility(ta_tinyscript_invocation *state, ta_binary64 argument, uint32_t method);
bool ta_integrity_level(ta_tinyscript_invocation *state, ta_binary64 argument, uint32_t method);
bool ta_static_operation(ta_tinyscript_invocation *state, unsigned intrinsic, ta_native_arguments args);
bool ta_legacy_set_parent(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 parent);
bool ta_reflect_property(ta_tinyscript_invocation *state, uint32_t method, ta_native_arguments args, ta_accessor_call *call);
bool ta_descriptors(ta_tinyscript_invocation *state, unsigned method, ta_property_query query);
bool ta_apply_descriptor(ta_tinyscript_invocation *state, unsigned method, ta_binary64 target,
                                ta_key key, ta_descriptor_input input);
bool ta_default_array_species(const ta_tinyscript_invocation *state, ta_binary64 list);
bool ta_define_array_result(ta_tinyscript_invocation *state);
bool ta_define_property(ta_tinyscript_invocation *state, unsigned method, ta_native_arguments args);
bool ta_apply_staged_properties(ta_tinyscript_invocation *state);
bool ta_finish_descriptor(ta_tinyscript_invocation *state);
bool ta_record_operation(ta_tinyscript_invocation *state, uint32_t intrinsic);
bool ta_value_predicate(ta_tinyscript_invocation *state);

/* builtin-error.c */
bool ta_ensure_error_prototype(ta_tinyscript_invocation *state, unsigned kind);
bool ta_error_cause(ta_tinyscript_invocation *state, ta_record *error, ta_binary64 options, ta_binary64 *deferred);
bool ta_invoke_error(ta_tinyscript_invocation *state, unsigned kind, ta_native_arguments args, ta_binary64 prototype);
bool ta_error_operation(ta_tinyscript_invocation *state, uint32_t intrinsic);

/* builtin-json.c */
bool ta_parse_json(ta_tinyscript_invocation *state);
bool ta_stringify_json(ta_tinyscript_invocation *state);

/* builtin-regexp.c */
uint32_t ta_regex_word(const uint8_t *p);
bool ta_regexp_prototype(ta_tinyscript_invocation *state);
bool ta_regexp_object(ta_tinyscript_invocation *state);

/* builtin-symbol.c */
bool ta_read_symbol(const ta_tinyscript_invocation *state, double ref, ta_symbol *out);
bool ta_symbol_operation(ta_tinyscript_invocation *state, uint32_t intrinsic);

/* builtin-global.c */
bool ta_invoke_escape(ta_tinyscript_invocation *state, ta_escape_operation operation, ta_binary64 argument);
bool ta_global_object(ta_tinyscript_invocation *state);
uint64_t ta_var_marker(void);
bool ta_script_environment(ta_tinyscript_invocation *state);
bool ta_read_intrinsic_binding(ta_tinyscript_invocation *state);
bool ta_constructor_original(ta_tinyscript_invocation *state);
bool ta_global_binding(ta_tinyscript_invocation *state, uint32_t intrinsic);

/* Small helpers the run loop and the built-ins inline. */

static inline double ta_pop(ta_tinyscript_invocation *invocation)
{
    return invocation->values[--invocation->value_count].number;
}

static inline bool ta_push_slot(ta_tinyscript_invocation *invocation, ta_binary64 value)
{
    if (invocation->value_count == TA_VALUE_DEPTH) {
        invocation->status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    invocation->values[invocation->value_count++] = value;
    return true;
}

static inline bool ta_push(ta_tinyscript_invocation *invocation, double value)
{
    return ta_push_slot(invocation, (ta_binary64){.number = value});
}

static inline bool ta_runtime_error(ta_tinyscript_invocation *invocation, ta_tinyscript_status status)
{
    invocation->status = status;
    return false;
}

/* Return through C helpers before transferring guest control. A caller of
 * a failed conversion must never resume midway through the old operation. */
static inline bool ta_language_error(ta_tinyscript_invocation *state, unsigned kind, const char *message)
{
    state->pending_error = kind;
    state->error_message = message;
    return false;
}

static inline ta_object *ta_object_at(const ta_tinyscript_invocation *state, double id, ta_object_kind kind)
{
    if (!(id >= 1 && id <= state->object_count) || (uint32_t)id != id) return NULL;
    ta_object *slot = state->objects - (uint32_t)id;
    return slot->kind == kind ? slot : NULL;
}

static inline const ta_bigint *ta_bigint_at(const ta_tinyscript_invocation *state, double id)
{
    const ta_object *slot = ta_object_at(state, id, TA_OBJECT_BIGINT);
    return slot ? slot->value.bigint : NULL;
}

static inline bool ta_store_object(ta_tinyscript_invocation *invocation, ta_object object)
{
    /* Payloads grow up and stable handle slots grow down. Adding a handle
     * only reserves its own slot. Live payloads and pointers never move. */
    uint32_t id = invocation->free_head;
    if (id) {
        invocation->free_head = invocation->objects[-(ptrdiff_t)id].value.next_free;
        if (invocation->importing_data) object.kept_next = invocation->free_head;
    } else {
        if (invocation->object_count == INT32_MAX ||
            sizeof object > invocation->managed.capacity - invocation->managed.used)
            return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        invocation->managed.capacity -= sizeof object;
        id = ++invocation->object_count;
    }
    invocation->objects[-(ptrdiff_t)id] = object;
    if (object.kind == TA_OBJECT_RECORD) object.value.ordinary.record->identity = id;
    double handle = id;
    return ta_push(invocation, (object.kind == TA_OBJECT_STRING || object.kind == TA_OBJECT_CLOSURE || object.kind == TA_OBJECT_BOUND_FUNCTION) ? -handle : handle);
}

static inline ta_binary64 ta_pack_value(uint8_t kind, double scalar)
{
    if (kind == TA_NUMBER)
        return (ta_binary64){.number = scalar == scalar ? scalar : ta_binary64_nan()};
    return (ta_binary64){.bits = ta_tag_prefix(kind) | (uint32_t)(int32_t)scalar};
}

static inline double ta_unpack_scalar(ta_binary64 word)
{
    if (ta_tag_kind(word.bits) == TA_NUMBER) return word.number;
    uint32_t bits = (uint32_t)word.bits;
    return bits <= INT32_MAX ? (double)bits : (double)bits - 4294967296.0;
}

static inline ta_ordered_table *ta_table_at(const ta_tinyscript_invocation *state, double ref, uint8_t type)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_TABLE);
    if (!slot) return NULL;
    ta_ordered_table *table = slot->value.table;
    return table->weak == ta_weak_collection_type(type) &&
        table->mapped == (type == TA_MAP || type == TA_WEAK_MAP) ? table : NULL;
}

static inline const ta_object *ta_iterator_object(const ta_tinyscript_invocation *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_ITERATOR);
}

static inline ta_record *ta_record_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_RECORD);
    return slot ? slot->value.ordinary.record : NULL;
}

static inline bool ta_same_property(const ta_key *left, const ta_key *right)
{
    return left->type == right->type && left->bits == right->bits &&
        left->tail.length == right->tail.length && (left->tail.data == right->tail.data || ta_equal(left->tail, right->tail));
}

static inline bool ta_record_put(ta_record *r, const ta_map_pair *pair, ta_arena *arena)
{
    return ta_record_store(r, pair, arena, false);
}

static inline ta_array *ta_array_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_ARRAY);
    return slot ? slot->value.array : NULL;
}

static inline ta_key ta_index_key(double index)
{
    if (index == 0) index = 0;
    else if (index != index) index = ta_binary64_nan();
    return (ta_key){.type = TA_NUMBER, .value = index, .bits = (ta_binary64){.number = index}.bits};
}

static inline ta_binary64 ta_record_ref(const ta_record *record)
{
    return record ? ta_pack_value(TA_RECORD, record->identity) : ta_pack_value(TA_NULL, 0);
}

static inline bool ta_callable(ta_binary64 v)
{
    uint8_t kind = ta_tag_kind(v.bits);
    return kind == TA_FUNCTION || kind == TA_NATIVE;
}

static inline bool ta_record_lookup(const ta_tinyscript_invocation *state, const ta_record *record, const ta_key *key, uint64_t *value)
{
    return record && (ta_record_own(record, key, value) || ta_chain_lookup(state, record->prototype, key, value, NULL));
}

/* Positive function references name image entries. Negative references name
 * fresh closure objects, including distinct evaluations of the same arrow. */
static inline ta_closure *ta_closure_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, -ref, TA_OBJECT_CLOSURE);
    return slot ? slot->value.closure : NULL;
}

static inline const ta_bound_function *ta_bound_at(const ta_tinyscript_invocation *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_FUNCTION || (int32_t)value.bits >= 0) return NULL;
    const ta_object *o = ta_object_at(state, -ta_unpack_scalar(value), TA_OBJECT_BOUND_FUNCTION);
    return o ? o->value.bound : NULL;
}

static inline ta_object *ta_cell_at(ta_tinyscript_invocation *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_CELL);
}

static inline void ta_write_ascii_units(ta_writer *out, ta_bytes text)
{
    ta_buffer *buffer = out->output;
    if (text.length > (buffer->capacity - buffer->length) / 2) { out->failed = true; return; }
    for (size_t i = 0; i < text.length; ++i) {
        buffer->data[buffer->length++] = text.data[i];
        buffer->data[buffer->length++] = 0;
    }
}

static inline ta_key ta_native_key(unsigned id)
{
    ta_key key = {.type = TA_STRING, .value = TA_NATIVE_NAME_REFERENCE + (int32_t)id};
    ta_bytes units = {ta_native_methods[id].units, ta_native_methods[id].length};
    if (units.length > sizeof ((ta_string_view *)0)->single) key.tail = units;
    else {
        key.bits = (uint64_t)units.length << 32;
        for (size_t i = 0; i < units.length; ++i) key.bits |= (uint64_t)units.data[i] << (8 * i);
    }
    return key;
}

static inline ta_key ta_fixed_key(int32_t reference)
{
    unsigned i = (unsigned)(reference - TA_FIELD_LENGTH);
    return (ta_key){.type = TA_STRING, .value = reference,
        .tail = {ta_field_names[i].units, ta_field_names[i].length}};
}

/* Literal string references name immutable UTF-16 records in the image.
 * Cache their canonical property keys once across all objects in a call. */
static inline bool ta_property_key(ta_tinyscript_invocation *state, ta_binary64 value, ta_key *key)
{
    int32_t ref = (int32_t)(uint32_t)value.bits;
    if (ta_tag_kind(value.bits) != TA_STRING || ref < 0) return ta_compute_property_key(state, value, key);
    unsigned slot = ((uint32_t)ref >> 1) % 32;
    if (state->image_keys[slot].name == ref) {
        *key = state->image_keys[slot].key;
        return true;
    }
    if (!ta_compute_property_key(state, value, key)) return false;
    state->image_keys[slot].name = ref;
    state->image_keys[slot].key = *key;
    return true;
}

static inline void ta_invalidate_fields(ta_tinyscript_invocation *state)
{
    for (unsigned i = 0; i < TA_FIELD_CACHE_SIZE; ++i) state->fields[i].object = 0;
}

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

static inline bool ta_get_plan(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_accessor_call *call)
{
    ta_binary64 *value = &state->values[state->value_count - 1];
    if (ta_tag_kind(value->bits) != TA_ACCESSOR) return true;
    ta_accessor_descriptor pair;
    if (!ta_accessor_pair(state, value->bits, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *value = ta_pack_value(TA_VOID, 0);
    if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits) {
        *value = receiver;
        return true;
    }
    if (!ta_callable(pair.get)) return true;
    if (!call) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *call = (ta_accessor_call){.receiver = receiver, .target = pair.get};
    return true;
}

static inline bool ta_hidden_field(ta_tinyscript_invocation *state, ta_record *record, ta_key key, ta_binary64 value)
{
    key.hidden = true;
    if (key.read_only) state->has_read_only_fields = true;
    ta_map_pair pair = {.key = key, .value = value.bits};
    return ta_record_put(record, &pair, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static inline uint32_t ta_integer_bits(double value)
{
    return (uint32_t)(int32_t)value;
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

/* ToUint32 truncates before reducing modulo 2^32. Extract the low bits
 * directly so non-finite and out-of-range Numbers never reach a C cast. */
static inline uint32_t ta_number_word(double number)
{
    uint64_t bits = (ta_binary64){.number = number}.bits;
    int exponent = (int)((bits >> 52) & 2047) - 1023;
    if (exponent < 0 || exponent >= 84) return 0;
    uint64_t mantissa = (bits & UINT64_C(0xfffffffffffff)) | (UINT64_C(1) << 52);
    uint32_t word = exponent < 52 ? (uint32_t)(mantissa >> (52 - exponent)) : (uint32_t)mantissa << (exponent - 52);
    return bits >> 63 ? 0u - word : word;
}

#endif
