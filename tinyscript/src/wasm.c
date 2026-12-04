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
typedef enum { TA_CONSTANT, TA_LOCAL, TA_TEMPORARY } ta_operand_kind;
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
    uint32_t instruction;
    uint32_t alternative;
    uint32_t base;
    uint8_t result;
    bool unreachable;
} ta_control;

typedef struct {
    ta_tinyscript_module *module;
    ta_prepared_function *function;
    ta_instruction *instructions;
    uint8_t *jump_top; /* Temporary destinations grow down in the reserved instruction space. */
    uint8_t values[TA_VALUE_DEPTH];
    ta_control control[TA_CONTROL_DEPTH];
    uint32_t value_count;
    uint32_t control_count;
    uint32_t count;
} ta_validation;

static uint8_t ta_byte(ta_input *input)
{
    if (input->position >= input->bytes.length) {
        input->failed = true;
        return 0;
    }
    return input->bytes.data[input->position++];
}

static uint32_t ta_unsigned(ta_input *input)
{
    uint32_t value = 0;
    for (uint32_t shift = 0; shift < 35; shift += 7) {
        uint8_t byte = ta_byte(input);
        if (input->failed || (shift == 28 && (byte & 240) != 0)) break;
        value |= (uint32_t)(byte & 127) << shift;
        if ((byte & 128) == 0) return value;
    }
    input->failed = true;
    return 0;
}

static int32_t ta_signed(ta_input *input)
{
    uint64_t value = 0;
    for (uint32_t shift = 0; shift < 35; shift += 7) {
        uint8_t byte = ta_byte(input);
        if (input->failed || (shift == 28 && (byte & 120) != 0 && (byte & 120) != 120)) break;
        value |= (uint64_t)(byte & 127) << shift;
        if ((byte & 128) == 0) {
            if ((byte & 64) != 0) value |= UINT64_MAX << (shift + 7);
            uint32_t low = (uint32_t)value;
            int32_t signed_value;
            ta_copy(&signed_value, &low, sizeof low);
            return signed_value;
        }
    }
    input->failed = true;
    return 0;
}

static uint64_t ta_signed64(ta_input *input)
{
    uint64_t bits = 0;
    for (unsigned shift = 0; shift <= 63; shift += 7) {
        uint8_t byte = ta_byte(input);
        if (input->failed || (shift == 63 && byte != 0 && byte != 127)) break;
        bits |= (uint64_t)(byte & 127) << shift;
        if ((byte & 128) == 0) {
            if (shift < 63 && (byte & 64) != 0) bits |= UINT64_MAX << (shift + 7);
            return bits;
        }
    }
    input->failed = true;
    return 0;
}

static double ta_double(ta_input *input)
{
    uint64_t bits = 0;
    for (uint32_t index = 0; index < 8; ++index)
        bits |= (uint64_t)ta_byte(input) << (index * 8);
    double number;
    ta_copy(&number, &bits, sizeof number);
    return number;
}

static ta_bytes ta_slice(ta_input *input, size_t count)
{
    if (input->failed || count > input->bytes.length - input->position) {
        input->failed = true;
        return (ta_bytes){0};
    }
    ta_bytes result = {input->bytes.data + input->position, count};
    input->position += count;
    return result;
}

static ta_bytes ta_read_name(ta_input *input)
{
    uint32_t length = ta_unsigned(input);
    ta_bytes name = ta_slice(input, length);
    if (!ta_valid_utf8(name)) input->failed = true;
    return name;
}

static bool ta_value_type(uint8_t kind)
{
    return kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_I64 || kind == TA_F32;
}

static bool ta_decode_types(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    module->type_count = ta_unsigned(input);
    if (module->type_count > TA_MAX_TYPES || module->type_count > (input->bytes.length - input->position) / 3) return false;
    module->types = ta_allocate(arena, module->type_count * sizeof *module->types, _Alignof(ta_type));
    if (module->type_count && !module->types) return false;
    for (uint32_t index = 0; index < module->type_count; ++index) {
        ta_type *type = &module->types[index];
        if (ta_byte(input) != 0x60) return false;
        uint32_t count = ta_unsigned(input);
        if (count > TA_LITERAL_FIELDS + 1) return false;
        type->count = (uint8_t)count;
        ta_bytes parameters = ta_slice(input, count);
        if (input->failed) return false;
        type->arguments = parameters.data;
        for (uint32_t parameter = 0; parameter < count; ++parameter)
            if (!ta_value_type(type->arguments[parameter])) return false;
        count = ta_unsigned(input);
        if (count > 1) return false;
        type->result = count ? ta_byte(input) : TA_VOID;
        if (count && !ta_value_type(type->result)) return false;
    }
    return true;
}

static bool ta_decode_imports(ta_input *input, ta_tinyscript_module *module)
{
    module->import_count = ta_unsigned(input);
    if (module->import_count > TA_ALL_INTRINSICS + TA_LITERAL_FIELDS) return false;
    for (uint32_t index = 0; index < module->import_count; ++index) {
        if (!ta_equal(ta_read_name(input), ta_text("tinyscript"))) return false;
        ta_bytes name = ta_read_name(input);
        uint32_t intrinsic = 0;
        while (intrinsic < TA_ALL_INTRINSICS && !ta_equal(name, ta_text(ta_intrinsics[intrinsic].name)))
            ++intrinsic;
        if (intrinsic == TA_ALL_INTRINSICS || ta_byte(input) != 0) return false;
        module->imports[index] = (uint8_t)intrinsic;
        uint32_t type_index = ta_unsigned(input);
        if (type_index >= module->type_count) return false;
        const ta_type *type = &module->types[type_index];
        uint8_t expected = ta_intrinsics[intrinsic].type;
        if (ta_signatures[expected].repeat_last) {
            uint8_t prefix = ta_signatures[expected].count;
            if (!prefix || type->result != ta_signatures[expected].result || type->count < prefix ||
                !ta_equal((ta_bytes){type->arguments, prefix}, (ta_bytes){ta_signatures[expected].arguments, prefix}))
                return false;
            for (unsigned i = prefix; i < type->count; ++i)
                if (type->arguments[i] != type->arguments[prefix - 1]) return false;
        } else if (ta_signatures[expected].frame) {
            if (type->result != TA_I64 || type->count < ta_signatures[expected].count || type->count > TA_MAX_PARAMETERS || type->arguments[type->count - 1] != TA_BOOLEAN)
                return false;
            for (unsigned i = 0; i + 1 < type->count; ++i)
                if (type->arguments[i] != TA_I64) return false;
        } else if (type->result != ta_signatures[expected].result ||
            type->count != ta_signatures[expected].count ||
            !ta_equal((ta_bytes){type->arguments, type->count},
                      (ta_bytes){ta_signatures[expected].arguments, ta_signatures[expected].count}))
            return false;
        module->functions[index].type = type;
        module->functions[index].name = name;
    }
    module->function_count = module->import_count;
    return true;
}

static bool ta_decode_functions(ta_input *input, ta_tinyscript_module *module)
{
    uint32_t count = ta_unsigned(input);
    if (count > TA_MAX_FUNCTIONS) return false;
    module->function_count = count + module->import_count;
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        uint32_t type = ta_unsigned(input);
        if (type >= module->type_count || module->types[type].count > TA_MAX_PARAMETERS) return false;
        module->functions[index].type = &module->types[type];
    }
    return true;
}

static bool ta_decode_tables(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (count > (input->bytes.length - input->position) / 3u ||
        count > (arena->capacity - arena->used) / sizeof(ta_funcref_table)) return false;
    module->table_count = count;
    if (!count) return true;
    module->tables = ta_allocate(arena, count * sizeof(ta_funcref_table), _Alignof(ta_funcref_table));
    if (module->tables == NULL) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (ta_byte(input) != 0x70) return false;
        uint32_t limits = ta_unsigned(input);
        uint32_t size = ta_unsigned(input);
        if (limits > 1 || (limits == 1 && ta_unsigned(input) < size) || input->failed ||
            size > (arena->capacity - arena->used) / sizeof(uint32_t)) return false;
        ta_funcref_table *table = &module->tables[i];
        table->length = size;
        table->slots = NULL;
        if (size) {
            table->slots = ta_allocate(arena, (size_t)size * sizeof(uint32_t), _Alignof(uint32_t));
            if (table->slots == NULL) return false;
            ta_zero(table->slots, (size_t)size * sizeof(uint32_t));
        }
    }
    return true;
}

static bool ta_decode_elements(ta_input *input, ta_tinyscript_module *module)
{
    uint32_t segments = ta_unsigned(input);
    for (uint32_t i = 0; i < segments; ++i) {
        uint32_t flags = ta_unsigned(input);
        if (flags != 0 && flags != 2 && flags != 4 && flags != 6) return false;
        uint32_t index = flags & 2 ? ta_unsigned(input) : 0;
        if (index >= module->table_count || ta_byte(input) != TA_OP_I32_CONST) return false;
        uint32_t offset = (uint32_t)ta_signed(input);
        if (ta_byte(input) != TA_OP_END) return false;
        if ((flags & 2) && ta_byte(input) != (flags == 2 ? 0 : 0x70)) return false;
        uint32_t count = ta_unsigned(input);
        ta_funcref_table *table = &module->tables[index];
        if (offset > table->length || count > table->length - offset) return false;
        for (uint32_t j = 0; j < count; ++j) {
            uint8_t opcode = flags & 4 ? ta_byte(input) : 0xd2;
            uint32_t slot = 0;
            if (opcode == 0xd2) { /* ref.func or a function-index element */
                uint32_t function = ta_unsigned(input);
                if (function >= module->function_count) return false;
                slot = function + 1;
            } else if (opcode != 0xd0 || ta_byte(input) != 0x70) return false;
            if ((flags & 4) && ta_byte(input) != TA_OP_END) return false;
            if (input->failed) return false;
            table->slots[offset + j] = slot;
        }
    }
    return !input->failed;
}

static bool ta_decode_exports(ta_input *input, ta_tinyscript_module *module)
{
    uint32_t count = ta_unsigned(input);
    if (count > TA_MAX_FUNCTIONS + 2u) return false;
    for (uint32_t export_index = 0; export_index < count; ++export_index) {
        ta_bytes name = ta_read_name(input);
        uint8_t kind = ta_byte(input);
        uint32_t index = ta_unsigned(input);
        if (name.length == 0) return false;
        for (uint32_t other = module->import_count; other < module->function_count; ++other)
            if (ta_equal(module->functions[other].name, name)) return false;
        if (ta_equal(name, ta_text("tinyscript.exception"))) {
            if (kind != 4 || module->exception_tag || index >= module->tag_count ||
                module->tags[index]->count != 1 || module->tags[index]->arguments[0] != TA_I64) return false;
            module->exception_tag = index + 1;
            continue;
        }
        if (kind == 2) {
            if (index != 0 || !module->memory_declared || module->memory_exported || !ta_equal(name, ta_text("memory"))) return false;
            module->memory_exported = true;
            continue;
        }
        if (kind != 0 || (module->memory_exported && ta_equal(name, ta_text("memory"))))
            return false;
        if (index < module->import_count || index >= module->function_count ||
            module->functions[index].name.length != 0) return false;
        module->functions[index].name = name;
    }
    return true;
}

static bool ta_push_type(ta_validation *state, uint8_t type)
{
    if (state->value_count == TA_VALUE_DEPTH) return false;
    state->values[state->value_count++] = type;
    return true;
}

static bool ta_pop_type(ta_validation *state, uint8_t type)
{
    const ta_control *control = &state->control[state->control_count - 1];
    if (state->value_count == control->base) return control->unreachable;
    uint8_t actual = state->values[--state->value_count];
    return actual == type || type == TA_VOID;
}

static bool ta_close_control(ta_validation *state, const ta_control *control)
{
    return (control->result == TA_VOID || ta_pop_type(state, control->result)) &&
        state->value_count == control->base;
}

static bool ta_control_instruction(ta_validation *state, ta_instruction *instruction)
{
    uint8_t opcode = instruction->opcode;
    ta_control *current = &state->control[state->control_count - 1];
    if (opcode == TA_OP_BLOCK || opcode == TA_OP_LOOP || opcode == TA_OP_IF || opcode == TA_OP_TRY_TABLE) {
        if ((opcode == TA_OP_IF && !ta_pop_type(state, TA_BOOLEAN)) ||
            state->control_count == TA_CONTROL_DEPTH)
            return false;
        state->control[state->control_count++] = (ta_control){
            .instruction = state->count, .alternative = TA_NO_TARGET,
            .base = state->value_count, .result = (uint8_t)instruction->number,
        };
        return true;
    }
    if (opcode == TA_OP_ELSE) {
        if (state->control_count <= 1 ||
            state->instructions[current->instruction].opcode != TA_OP_IF ||
            current->alternative != TA_NO_TARGET || !ta_close_control(state, current))
            return false;
        state->instructions[current->instruction].target = state->count + 1;
        current->alternative = state->count;
        current->unreachable = false;
        return true;
    }
    if (opcode == TA_OP_END) {
        bool outer = state->control_count == 1;
        if (!ta_close_control(state, current)) return false;
        if (!outer) {
            ta_instruction *opener = &state->instructions[current->instruction];
            opener->block_end = state->count + 1;
            if (current->alternative == TA_NO_TARGET) {
                if (opener->opcode == TA_OP_IF && current->result != TA_VOID) return false;
                opener->target = state->count + 1;
            } else {
                state->instructions[current->alternative].target = state->count + 1;
            }
        }
        --state->control_count;
        return outer || current->result == TA_VOID || ta_push_type(state, current->result);
    }
    if (opcode == TA_OP_BR || opcode == TA_OP_BR_IF) {
        if (instruction->argument >= state->control_count ||
            (opcode == TA_OP_BR_IF && !ta_pop_type(state, TA_BOOLEAN))) return false;
        uint32_t level = state->control_count - 1 - instruction->argument;
        const ta_control *target = &state->control[level];
        bool loop = level != 0 && state->instructions[target->instruction].opcode == TA_OP_LOOP;
        uint8_t result = loop ? TA_VOID : target->result;
        instruction->carries_value = result != TA_VOID;
        instruction->trims_stack = state->value_count != target->base + (result != TA_VOID);
        instruction->block_end = target->base;
        instruction->target = level == 0 ? TA_NO_TARGET : target->instruction;
        if (result != TA_VOID && !ta_pop_type(state, result)) return false;
        if (opcode == TA_OP_BR_IF)
            return result == TA_VOID || ta_push_type(state, result);
        state->value_count = current->base;
        current->unreachable = true;
        return true;
    }
    if (opcode == TA_OP_RETURN && state->function->type->result != TA_VOID &&
        !ta_pop_type(state, state->function->type->result)) return false;
    state->value_count = current->base;
    current->unreachable = true;
    return true;
}

static bool ta_validate_call(ta_validation *state, const ta_type *type)
{
    uint32_t count = type->count;
    while (count != 0)
        if (!ta_pop_type(state, type->arguments[--count])) return false;
    return type->result == TA_VOID || ta_push_type(state, type->result);
}

static bool ta_validate_instruction(ta_validation *state, ta_instruction *instruction)
{
    uint32_t argument = instruction->argument;
    uint8_t opcode = instruction->opcode;
    if (opcode >= TA_OP_I32_LOAD && opcode <= TA_OP_I64_STORE32) {
        uint8_t lane = ta_memory_ops[opcode - TA_OP_I32_LOAD].lane;
        if (!state->module->memory_declared) return false;
        if (opcode >= TA_OP_I32_STORE) {
            state->module->memory_writable = true;
            return ta_pop_type(state, lane) && ta_pop_type(state, TA_BOOLEAN);
        }
        return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, lane);
    }
    if (opcode >= TA_OP_F32_EQ && opcode <= TA_OP_F32_GE)
        return ta_pop_type(state, TA_F32) && ta_pop_type(state, TA_F32) && ta_push_type(state, TA_BOOLEAN);
    if (opcode >= TA_OP_F32_ABS && opcode <= TA_OP_F32_SQRT)
        return ta_pop_type(state, TA_F32) && ta_push_type(state, TA_F32);
    if (opcode >= TA_OP_F32_ADD && opcode <= TA_OP_F32_COPYSIGN)
        return ta_pop_type(state, TA_F32) && ta_pop_type(state, TA_F32) && ta_push_type(state, TA_F32);
    if (opcode >= TA_OP_I64_EQ && opcode <= TA_OP_I64_GE_U)
        return ta_pop_type(state, TA_I64) && ta_pop_type(state, TA_I64) && ta_push_type(state, TA_BOOLEAN);
    if (opcode >= TA_OP_I64_ADD && opcode <= TA_OP_I64_ROTR)
        return ta_pop_type(state, TA_I64) && ta_pop_type(state, TA_I64) && ta_push_type(state, TA_I64);
    switch (instruction->opcode) {
        case TA_OP_THROW:
            if (argument >= state->module->tag_count || !ta_validate_call(state, state->module->tags[argument])) return false;
            return ta_control_instruction(state, instruction);
        case TA_OP_TRY_TABLE: case TA_OP_UNREACHABLE: case TA_OP_BLOCK: case TA_OP_LOOP: case TA_OP_IF:
        case TA_OP_ELSE: case TA_OP_END: case TA_OP_BR: case TA_OP_BR_IF: case TA_OP_BR_TABLE: case TA_OP_RETURN:
            return ta_control_instruction(state, instruction);
        case TA_OP_CALL: {
            if (argument >= state->module->function_count) return false;
            if (argument < state->module->import_count) {
                switch (state->module->imports[argument]) {
                    case TA_INTRINSIC_NUMBER_INT32: instruction->register_opcode = TA_REG_TO_INT32; break;
                    case TA_INTRINSIC_NUMBER_CASE_INDEX: instruction->register_opcode = TA_REG_CASE_INDEX; break;
                    case TA_INTRINSIC_NUMBER_REMAINDER: instruction->register_opcode = TA_REG_REMAINDER; break;
                    case TA_INTRINSIC_READ_INTRINSIC_BINDING: instruction->register_opcode = TA_REG_INTRINSIC_BINDING; break;
                    case TA_INTRINSIC_CALL_UNARY: instruction->register_opcode = TA_REG_CALL_UNARY; break;
                    case TA_INTRINSIC_VALUE_ADD: instruction->register_opcode = TA_REG_VALUE_ADD; break;
                    case TA_INTRINSIC_VALUE_NUMBER: instruction->register_opcode = TA_REG_BOX_NUMBER; break;
                    case TA_INTRINSIC_VALUE_DEFAULT: instruction->register_opcode = TA_REG_DEFAULT; break;
                    case TA_INTRINSIC_VALUE_NUMERIC_PLUS: case TA_INTRINSIC_VALUE_TO_NUMBER: instruction->register_opcode = TA_REG_TO_NUMBER; break;
                    case TA_INTRINSIC_VALUE_READ_FIELD: instruction->register_opcode = TA_REG_VALUE_FIELD_READ; break;
                    case TA_INTRINSIC_OBJECT_READ_FIELD: instruction->register_opcode = TA_REG_FIELD_READ; break;
                    case TA_INTRINSIC_MAP_GET: instruction->register_opcode = TA_REG_MAP_GET; break;
                    case TA_INTRINSIC_MAP_HAS: instruction->register_opcode = TA_REG_MAP_HAS; break;
                    case TA_INTRINSIC_ITER_STEP: instruction->register_opcode = TA_REG_ITER_STEP; break;
                    case TA_INTRINSIC_ARRAY_WRITE: instruction->register_opcode = TA_REG_ARRAY_WRITE; break;
                    case TA_INTRINSIC_ARRAY_READ: instruction->register_opcode = TA_REG_ARRAY_READ; break;
                    default: break;
                }
            }
            return ta_validate_call(state, state->module->functions[argument].type);
        }
        case TA_OP_CALL_INDIRECT:
            return argument < state->module->type_count && instruction->table_index < state->module->table_count &&
                ta_pop_type(state, TA_BOOLEAN) && ta_validate_call(state, &state->module->types[argument]);
        case TA_OP_DROP: return ta_pop_type(state, TA_VOID);
        case TA_OP_GLOBAL_GET: case TA_OP_GLOBAL_SET: {
            if (argument >= state->module->global_count) return false;
            const ta_global *global = &state->module->globals[argument];
            instruction->bits = global->initial.bits;
            instruction->global_slot = global->slot;
            if (opcode == TA_OP_GLOBAL_SET) return global->slot && ta_pop_type(state, global->type);
            return ta_push_type(state, global->type);
        }
        case TA_OP_LOCAL_GET: case TA_OP_LOCAL_SET: case TA_OP_LOCAL_TEE:
            if (argument >= state->function->local_count) return false;
            if (instruction->opcode == TA_OP_LOCAL_GET)
                return ta_push_type(state, state->function->local_types[argument]);
            if (!ta_pop_type(state, state->function->local_types[argument])) return false;
            return instruction->opcode == TA_OP_LOCAL_SET || ta_push_type(state, state->function->local_types[argument]);
        case TA_OP_F32_CONST: return ta_push_type(state, TA_F32);
        case TA_OP_F64_PROMOTE_F32: return ta_pop_type(state, TA_F32) && ta_push_type(state, TA_NUMBER);
        case TA_OP_F32_DEMOTE_F64: return ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_F32);
        case TA_OP_I32_TRUNC_F32_S: case TA_OP_I32_TRUNC_F32_U: case TA_OP_I32_REINTERPRET_F32:
            return ta_pop_type(state, TA_F32) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_I64_TRUNC_F32_S: case TA_OP_I64_TRUNC_F32_U:
            return ta_pop_type(state, TA_F32) && ta_push_type(state, TA_I64);
        case TA_OP_F32_CONVERT_I32_S: case TA_OP_F32_CONVERT_I32_U: case TA_OP_F32_REINTERPRET_I32:
            return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_F32);
        case TA_OP_F32_CONVERT_I64_S: case TA_OP_F32_CONVERT_I64_U:
            return ta_pop_type(state, TA_I64) && ta_push_type(state, TA_F32);
        case TA_OP_I64_CONST: return ta_push_type(state, TA_I64);
        case TA_OP_I64_EQZ: case TA_OP_I32_WRAP_I64: return ta_pop_type(state, TA_I64) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_I64_EXTEND_I32_S: case TA_OP_I64_EXTEND_I32_U: return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_I64);
        case TA_OP_I64_REINTERPRET_F64: return ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_I64);
        case TA_OP_F64_REINTERPRET_I64: return ta_pop_type(state, TA_I64) && ta_push_type(state, TA_NUMBER);
        case TA_OP_I64_CLZ: case TA_OP_I64_CTZ: case TA_OP_I64_POPCNT:
        case TA_OP_I64_EXTEND8_S: case TA_OP_I64_EXTEND16_S: case TA_OP_I64_EXTEND32_S:
            return ta_pop_type(state, TA_I64) && ta_push_type(state, TA_I64);
        case TA_OP_I32_CONST: return ta_push_type(state, TA_BOOLEAN);
        case TA_OP_F64_CONST: return ta_push_type(state, TA_NUMBER);
        case TA_OP_I32_EQZ: case TA_OP_I32_CLZ: case TA_OP_I32_CTZ: case TA_OP_I32_POPCNT:
            return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_MEMORY_SIZE: case TA_OP_MEMORY_GROW:
            return state->module->memory_declared && !argument &&
                (opcode == TA_OP_MEMORY_SIZE || ta_pop_type(state, TA_BOOLEAN)) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_I32_LT_S: case TA_OP_I32_GT_S:
        case TA_OP_I32_LE_S: case TA_OP_I32_GE_S:
        case TA_OP_I32_ADD: case TA_OP_I32_SUB: case TA_OP_I32_MUL:
        case TA_OP_I32_LT_U: case TA_OP_I32_GT_U: case TA_OP_I32_LE_U: case TA_OP_I32_GE_U:
        case TA_OP_I32_DIV_S: case TA_OP_I32_DIV_U: case TA_OP_I32_REM_S: case TA_OP_I32_REM_U:
        case TA_OP_I32_AND: case TA_OP_I32_OR: case TA_OP_I32_XOR: case TA_OP_I32_SHL:
        case TA_OP_I32_SHR_S: case TA_OP_I32_SHR_U: case TA_OP_I32_ROTL: case TA_OP_I32_ROTR:
            return ta_pop_type(state, TA_BOOLEAN) && ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_I32_TRUNC_F64_S: case TA_OP_I32_TRUNC_F64_U: return ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_I64_TRUNC_F64_S: case TA_OP_I64_TRUNC_F64_U: return ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_I64);
        case TA_OP_F64_CONVERT_I64_S: case TA_OP_F64_CONVERT_I64_U: return ta_pop_type(state, TA_I64) && ta_push_type(state, TA_NUMBER);
        case TA_OP_I32_EXTEND8_S: case TA_OP_I32_EXTEND16_S: return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_F64_CONVERT_I32_U: case TA_OP_F64_CONVERT_I32_S: return ta_pop_type(state, TA_BOOLEAN) && ta_push_type(state, TA_NUMBER);
        case TA_OP_F64_ABS: case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC:
        case TA_OP_F64_NEAREST: case TA_OP_F64_SQRT: case TA_OP_F64_NEG: return ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_NUMBER);
        case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_LE:
        case TA_OP_F64_GT: case TA_OP_F64_GE:
            return ta_pop_type(state, TA_NUMBER) && ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_BOOLEAN);
        case TA_OP_F64_COPYSIGN: case TA_OP_F64_MIN: case TA_OP_F64_MAX:
        case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
            return ta_pop_type(state, TA_NUMBER) && ta_pop_type(state, TA_NUMBER) && ta_push_type(state, TA_NUMBER);
        default: return false;
    }
}

static bool ta_decode_handlers(ta_input *input, ta_validation *state, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    ta_prepared_function *fn = state->function;
    if (count > (input->bytes.length - input->position) / 2 ||
        count > (arena->capacity - arena->used) / sizeof(ta_handler) ||
        count > UINT32_MAX - fn->handler_count) return false;
    if (!count) return true;
    ta_handler *handlers = ta_allocate(arena, count * sizeof *handlers, _Alignof(ta_handler));
    if (!handlers) return false;
    if (!fn->handler_count) fn->handlers = handlers;
    fn->handler_count += count;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t kind = ta_byte(input);
        uint32_t tag = TA_NO_TARGET;
        uint8_t payload = TA_VOID;
        if (kind == 0) {
            tag = ta_unsigned(input);
            if (tag >= state->module->tag_count) return false;
            const ta_type *type = state->module->tags[tag];
            if (type->count > 1) return false; /* Multi-value block labels are not yet decoded. */
            if (type->count) payload = type->arguments[0];
        } else if (kind != 2) return false; /* catch_ref needs an exnref operand. */
        uint32_t depth = ta_unsigned(input);
        if (depth >= state->control_count) return false;
        uint32_t level = state->control_count - depth - 1;
        const ta_control *label = &state->control[level];
        bool loop = level && state->instructions[label->instruction].opcode == TA_OP_LOOP;
        if (payload != (loop ? TA_VOID : label->result)) return false;
        handlers[i] = (ta_handler){state->count, tag, level ? label->instruction : TA_NO_TARGET, label->base};
    }
    return !input->failed;
}

static bool ta_decode_jump_table(ta_input *input, ta_validation *state, ta_instruction *op)
{
    uint32_t count = ta_unsigned(input);
    if (input->failed || count >= input->bytes.length - input->position || !ta_pop_type(state, TA_BOOLEAN))
        return false;
    size_t entries = (size_t)count + 1;
    const uint8_t *limit = (uint8_t *)(state->instructions + state->count + 1);
    if (limit > state->jump_top || entries > (size_t)(state->jump_top - limit) / sizeof(ta_jump)) return false;
    state->jump_top -= entries * sizeof(ta_jump);
    op->argument = count;
    op->jumps = (ta_jump *)(void *)state->jump_top;
    uint8_t result = TA_VOID;
    for (uint32_t i = 0; i <= count; ++i) {
        uint32_t depth = ta_unsigned(input);
        if (depth >= state->control_count || input->failed) return false;
        uint32_t level = state->control_count - depth - 1;
        const ta_control *label = &state->control[level];
        bool loop = level && state->instructions[label->instruction].opcode == TA_OP_LOOP;
        uint8_t lane = loop ? TA_VOID : label->result;
        if (i && lane != result) return false;
        result = lane;
        op->jumps[i] = (ta_jump){level ? label->instruction : TA_NO_TARGET, label->base};
    }
    op->carries_value = result != TA_VOID;
    return result == TA_VOID || ta_pop_type(state, result);
}

static bool ta_decode_instruction(ta_input *input, ta_validation *state, ta_arena *arena)
{
    uint8_t opcode = ta_byte(input);
    if (ta_instructions[opcode].name == NULL) return false;
    ta_instruction instruction = {.opcode = opcode, .target = TA_NO_TARGET,
                                  .starts_empty = state->value_count == 0};
    switch (ta_instructions[opcode].operand) {
        case TA_LABELS:
            if (!ta_decode_jump_table(input, state, &instruction)) return false;
            break;
        case TA_INDIRECT:
            instruction.argument = ta_unsigned(input);
            instruction.table_index = ta_unsigned(input);
            break;
        case TA_INDEX: instruction.argument = ta_unsigned(input); break;
        case TA_SIGNED64: instruction.bits = ta_signed64(input); break;
        case TA_SIGNED: instruction.number = (double)ta_signed(input); break;
        case TA_SINGLE:
            for (unsigned i = 0; i < 4; ++i) instruction.bits |= (uint32_t)ta_byte(input) << (8 * i);
            break;
        case TA_DOUBLE: instruction.number = ta_double(input); break;
        case TA_BLOCK: case TA_HANDLERS:
            instruction.number = ta_byte(input);
            if (instruction.number != (double)TA_VOID && !ta_value_type((uint8_t)instruction.number)) return false;
            if (opcode == TA_OP_TRY_TABLE && !ta_decode_handlers(input, state, arena)) return false;
            break;
        case TA_MEMORY: {
            uint32_t alignment = ta_unsigned(input);
            if (alignment > ta_memory_ops[opcode - TA_OP_I32_LOAD].align) return false;
            instruction.argument = ta_unsigned(input);
            break;
        }
        default: break;
    }
    if (input->failed || (uint8_t *)(state->instructions + state->count + 1) > state->jump_top ||
        !ta_validate_instruction(state, &instruction)) return false;
    state->instructions[state->count++] = instruction;
    return true;
}

typedef struct {
    ta_operand_reference operands[TA_REGION_INSTRUCTIONS];
    ta_numeric_operation operations[TA_REGION_OPERATIONS];
    uint32_t operand_count;
    uint8_t operation_count;
    bool guarded;
    bool writes;
} ta_region_builder;

static bool ta_region_operand(ta_region_builder *builder, const ta_instruction *operation)
{
    if (builder->writes) return false; /* A mutation must finish the expression. */
    uint8_t opcode = operation->register_opcode ? operation->register_opcode : operation->opcode;
    if (opcode == TA_OP_LOCAL_GET) {
        builder->operands[builder->operand_count++] = (ta_operand_reference){
            .index = operation->argument, .kind = TA_LOCAL,
        };
        return true;
    }
    if (opcode == TA_OP_F64_CONST || opcode == TA_OP_I32_CONST || opcode == TA_OP_I64_CONST) {
        builder->operands[builder->operand_count++] = (ta_operand_reference){
            .constant = operation->number, .kind = TA_CONSTANT,
        };
        return true;
    }
    /* i32 lanes are already represented as exact signed doubles. */
    if (opcode == TA_OP_I64_REINTERPRET_F64 || opcode == TA_OP_F64_REINTERPRET_I64 ||
        opcode == TA_OP_F64_CONVERT_I32_S) return builder->operand_count > 0;
    bool integral = opcode >= TA_OP_F64_CEIL && opcode <= TA_OP_F64_NEAREST;
    bool unary = integral || opcode == TA_REG_INTRINSIC_BINDING || opcode == TA_REG_LOOKUP_RETURN || opcode == TA_REG_TO_INT32 || opcode == TA_OP_I32_CLZ || opcode == TA_OP_I32_EQZ || opcode == TA_OP_F64_NEG || opcode == TA_REG_BOX_NUMBER || opcode == TA_REG_TO_NUMBER || opcode == TA_REG_ITER_STEP;
    bool binary = opcode == TA_REG_VALUE_ADD || opcode == TA_REG_CALL_UNARY || opcode == TA_OP_I32_MUL || opcode == TA_OP_I32_EQ || opcode == TA_OP_I64_EQ || (opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE) ||
        (opcode >= TA_OP_F64_ADD && opcode <= TA_OP_F64_MAX) ||
        opcode == TA_REG_REMAINDER || opcode == TA_REG_CASE_INDEX || opcode == TA_REG_ARRAY_READ || opcode == TA_REG_DEFAULT || opcode == TA_REG_MAP_GET || opcode == TA_REG_MAP_HAS || opcode == TA_REG_FIELD_READ || opcode == TA_REG_VALUE_FIELD_READ;
    bool write = opcode == TA_REG_ARRAY_WRITE;
    if ((!unary && !binary && !write) || builder->operation_count == TA_REGION_OPERATIONS ||
        builder->operand_count < (write ? 3u : unary ? 1u : 2u)) return false;
    ta_operand_reference third = {0};
    if (write) {
        third = builder->operands[--builder->operand_count];
        builder->writes = builder->guarded = true;
    }
    if (opcode == TA_REG_ITER_STEP) builder->writes = builder->guarded = true;
    if (opcode == TA_REG_INTRINSIC_BINDING || opcode == TA_REG_CALL_UNARY || opcode == TA_REG_VALUE_ADD ||
        opcode == TA_REG_ARRAY_READ || opcode == TA_REG_TO_NUMBER || opcode == TA_REG_MAP_GET || opcode == TA_REG_MAP_HAS || opcode == TA_REG_FIELD_READ || opcode == TA_REG_VALUE_FIELD_READ) builder->guarded = true;
    ta_operand_reference right = builder->operands[--builder->operand_count];
    ta_operand_reference left = unary ? right : builder->operands[--builder->operand_count];
    if (opcode == TA_REG_LOOKUP_RETURN) {
        right = (ta_operand_reference){.kind = TA_CONSTANT, .constant = operation->argument};
        builder->guarded = true; /* Preserve the ordinary call-frame limit. */
    }
    /* Number(list[i]) can check the loaded lane in the same operation.
     * On a different type the original WASM performs full JS conversion. */
    if (opcode == TA_REG_TO_NUMBER && left.kind == TA_TEMPORARY &&
        builder->operations[left.index].opcode == TA_REG_ARRAY_READ) {
        builder->operations[left.index].opcode = TA_REG_ARRAY_NUMBER;
        builder->operands[builder->operand_count++] = left;
        return true;
    }
    uint32_t index = builder->operation_count++;
    builder->operations[index] = (ta_numeric_operation){left, right, opcode, third};
    builder->operands[builder->operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
    return true;
}

typedef struct { uint32_t taken, skipped; } ta_choice_cost;

static bool ta_choice_input(const ta_instruction *op, ta_operand_reference *operand)
{
    if (op->opcode == TA_OP_LOCAL_GET) {
        *operand = (ta_operand_reference){.kind = TA_LOCAL, .index = op->argument};
    } else if (op->opcode == TA_OP_I32_CONST || op->opcode == TA_OP_F64_CONST || op->opcode == TA_OP_I64_CONST) {
        *operand = (ta_operand_reference){.kind = TA_CONSTANT, .constant = op->number};
    } else return false;
    return true;
}

/* Pure arms that differ in a single input can share the entire expression.
 * Select the input in a register and charge the length of the executed arm. */
static ta_choice_cost ta_region_choice(ta_region_builder *builder, const ta_prepared_function *fn, uint32_t pc)
{
    const ta_instruction *ops = fn->instructions;
    if (ops[pc].opcode != TA_OP_IF || ops[pc].number == (double)TA_VOID || builder->writes || !builder->operand_count)
        return (ta_choice_cost){0};
    uint32_t other = ops[pc].target;
    if (other < pc + 3 || other >= fn->count || ops[other - 1].opcode != TA_OP_ELSE) return (ta_choice_cost){0};
    uint32_t length = other - pc - 2, end = ops[other - 1].target;
    if (end > fn->count || end <= other || end - other != length + 1 || length > TA_REGION_OPERATIONS ||
        ops[end - 1].opcode != TA_OP_END || length >= TA_REGION_INSTRUCTIONS - builder->operand_count)
        return (ta_choice_cost){0};
    ta_region_builder merged = *builder;
    ta_operand_reference condition = merged.operands[--merged.operand_count];
    bool choice = false;
    for (uint32_t i = 0; i < length; ++i) {
        const ta_instruction *left = &ops[pc + 1 + i], *right = &ops[other + i];
        ta_operand_reference a, b;
        if (ta_choice_input(left, &a) && ta_choice_input(right, &b)) {
            if (left->opcode != right->opcode || left->bits != right->bits || left->argument != right->argument) {
                if (choice || merged.operation_count == TA_REGION_OPERATIONS) return (ta_choice_cost){0};
                uint32_t index = merged.operation_count++;
                merged.operations[index] = (ta_numeric_operation){.left = condition, .opcode = TA_REG_SELECT,
                    .right = a, .third = b};
                merged.operands[merged.operand_count++] = (ta_operand_reference){.index = index, .kind = TA_TEMPORARY};
                choice = true;
                continue;
            }
        } else if (left->opcode != right->opcode || left->opcode < TA_OP_F64_ADD || left->opcode > TA_OP_F64_MAX)
            return (ta_choice_cost){0};
        if (!ta_region_operand(&merged, left)) return (ta_choice_cost){0};
    }
    if (merged.operand_count != builder->operand_count) return (ta_choice_cost){0};
    *builder = merged;
    return (ta_choice_cost){.taken = end - pc, .skipped = length + 1};
}

typedef struct {
    double values[TA_MAX_LOCALS];
    uint32_t first;
    uint32_t count;
} ta_register_constants;

static bool ta_register_for(ta_register_constants *pool, ta_operand_reference operand, uint8_t *reg)
{
    if (operand.kind == TA_LOCAL) {
        *reg = (uint8_t)operand.index;
    } else if (operand.kind == TA_TEMPORARY) {
        *reg = (uint8_t)(pool->first - TA_REGION_OPERATIONS + operand.index);
    } else {
        /* Bytewise identity keeps negative zero distinct. */
        uint64_t bits = (ta_binary64){.number = operand.constant}.bits;
        uint32_t i = 0;
        while (i < pool->count && (ta_binary64){.number = pool->values[i]}.bits != bits) ++i;
        if (i == pool->count) {
            if (pool->first + i >= TA_MAX_LOCALS) return false;
            pool->values[pool->count++] = operand.constant;
        }
        *reg = (uint8_t)(pool->first + i);
    }
    return true;
}

typedef struct {
    ta_register_op ops[TA_BLOCK_OPERATIONS];
    uint8_t alternatives[TA_BLOCK_OPERATIONS];
    bool selects;
    uint32_t count;
    uint32_t linear_end;
    uint32_t next;
    uint32_t taken;
    uint32_t cost;
    uint8_t condition;
    bool branch_on_zero;
    bool extended;
    uint8_t write_operand;
} ta_block_builder;

static bool ta_register_expression(ta_register_constants *pool, ta_block_builder *block,
                                   const ta_region_builder *expression, uint8_t *result)
{
    for (uint32_t i = 0; i < expression->operation_count; ++i) {
        const ta_numeric_operation *op = &expression->operations[i];
        ta_register_op prepared = {.opcode = op->opcode, .destination = (uint8_t)(pool->first - TA_REGION_OPERATIONS + i)};
        if (!ta_register_for(pool, op->left, &prepared.left) ||
            !ta_register_for(pool, op->right, &prepared.right)) return false;
        if (op->opcode >= TA_REG_REMAINDER || op->opcode == TA_OP_I64_EQ || op->opcode == TA_OP_I32_MUL ||
            op->opcode == TA_OP_I32_CLZ) block->extended = true;
        if (op->opcode == TA_REG_SELECT) {
            block->selects = true;
            if (!ta_register_for(pool, op->third, &block->alternatives[block->count])) return false;
        }
        if (op->opcode == TA_REG_ARRAY_WRITE && !ta_register_for(pool, op->third, &block->write_operand)) return false;
        block->ops[block->count++] = prepared;
    }
    return ta_register_for(pool, expression->operands[0], result);
}

/* Register expressions consume only their own inputs. Values held beneath
 * them, for example a resolved callee, stay rooted on the WASM stack. */
static bool ta_prepare_block(const ta_prepared_function *fn, uint32_t start,
                             ta_register_constants *pool, ta_block_builder *block)
{
    uint32_t pc = start;
    while (pc + 1 < fn->count && block->cost < TA_BLOCK_INSTRUCTIONS &&
           block->count + TA_REGION_OPERATIONS + 1 <= TA_BLOCK_OPERATIONS) {
        const ta_instruction *current = &fn->instructions[pc];
        if (current->opcode == TA_OP_BLOCK || current->opcode == TA_OP_LOOP || current->opcode == TA_OP_END) {
            ++pc;
            ++block->cost;
            continue;
        }
        if (current->opcode == TA_OP_BR && !current->trims_stack && !current->carries_value) {
            block->linear_end = pc + 1;
            block->next = current->target;
            ++block->cost;
            return true;
        }
        ta_region_builder expression = {0};
        uint32_t end = pc;
        uint32_t skipped = 0, called = 0;
        while (end < fn->count && end - pc < TA_REGION_INSTRUCTIONS) {
            if (ta_region_operand(&expression, &fn->instructions[end])) {
                if (fn->instructions[end].register_opcode == TA_REG_LOOKUP_RETURN)
                    called += fn->instructions[end].block_end;
                ++end;
            }
            else {
                ta_choice_cost choice = ta_region_choice(&expression, fn, end);
                if (!choice.taken) break;
                end += choice.taken;
                skipped += choice.skipped;
            }
        }
        if (end == fn->count || end == pc || expression.operand_count != 1) break;
        /* Guarded expressions may return to the interpreter. At entry,
         * no visible assignment or effect from this block has run. */
        if (expression.guarded && pc != start) break;
        const ta_instruction *terminal = &fn->instructions[end];
        bool jump_store = terminal->opcode == TA_OP_BR && terminal->carries_value &&
            !terminal->trims_stack && fn->instructions[terminal->target].opcode == TA_OP_LOCAL_SET;
        bool table = terminal->opcode == TA_OP_BR_TABLE && !terminal->carries_value && current->starts_empty;
        bool branch = table || terminal->opcode == TA_OP_IF || (terminal->opcode == TA_OP_BR_IF &&
            !terminal->trims_stack && !terminal->carries_value);
        bool discard = terminal->opcode == TA_OP_DROP;
        if (!jump_store && !branch && !discard && terminal->opcode != TA_OP_LOCAL_SET) break;
        uint8_t result;
        if (!ta_register_expression(pool, block, &expression, &result)) return false;
        block->cost += end - pc + 1 - skipped + called;
        pc = end + 1;
        if (table) {
            block->condition = result;
            block->extended = true;
            block->taken = TA_TABLE_TARGET;
            block->next = end;
            block->linear_end = pc;
            return true;
        }
        if (branch) {
            block->condition = result;
            block->branch_on_zero = terminal->opcode == TA_OP_IF;
            block->taken = terminal->target;
            break;
        }
        if (discard) {
            if (expression.guarded) break;
            continue;
        }
        uint8_t destination = (uint8_t)(jump_store ? fn->instructions[terminal->target].argument : terminal->argument);
        if (expression.operation_count != 0) block->ops[block->count - 1].destination = destination;
        else block->ops[block->count++] = (ta_register_op){.opcode = TA_OP_LOCAL_GET, .left = result, .right = result, .destination = destination};
        if (jump_store) {
            block->linear_end = pc;
            block->next = terminal->target + 1;
            ++block->cost;
            return true;
        }
        if (expression.guarded) break;
    }
    block->linear_end = pc;
    block->next = pc;
    return block->cost != 0;
}

/* A function whose every reachable path simply selects and returns a
 * literal can supply a value directly to its caller's register expression.
 * Retain the original table and instructions for debugging and short fuel
 * slices. No code or constants are duplicated in the prepared module. */
static uint32_t ta_return_table(const ta_prepared_function *fn)
{
    if (fn->type->count != 1) return 0;
    const ta_instruction *ops = fn->instructions;
    uint32_t pc = 0;
    while (pc < fn->count && ops[pc].opcode == TA_OP_BLOCK) ++pc;
    if (pc >= fn->count || ops[pc].opcode != TA_OP_LOCAL_GET || ops[pc].argument != 0) return 0;
    ++pc;
    if (fn->type->arguments[0] == TA_NUMBER) {
        if (fn->count - pc < 2 || ops[pc].opcode != TA_OP_I32_CONST ||
            ops[pc + 1].register_opcode != TA_REG_CASE_INDEX) return 0;
        pc += 2;
    } else if (fn->type->arguments[0] != TA_BOOLEAN) return 0;
    if (pc >= fn->count || pc >= TA_BLOCK_INSTRUCTIONS || ops[pc].opcode != TA_OP_BR_TABLE ||
        ops[pc].carries_value) return 0;
    for (uint32_t i = 0; i <= ops[pc].argument; ++i) {
        uint32_t target = ops[pc].jumps[i].target;
        if (target >= fn->count - 1 || ops[target + 1].opcode != TA_OP_RETURN) return 0;
        uint8_t op = ops[target].opcode;
        if (!((op == TA_OP_F64_CONST && fn->type->result == TA_NUMBER) ||
              (op == TA_OP_I32_CONST && fn->type->result == TA_BOOLEAN) ||
              (op == TA_OP_I64_CONST && fn->type->result == TA_I64))) return 0;
    }
    return pc;
}

static void ta_prepare_regions(ta_prepared_function *fn, ta_arena *arena)
{
    ta_register_constants pool = {.first = fn->local_count + TA_REGION_OPERATIONS};
    if (pool.first >= TA_MAX_LOCALS || fn->count < 4) return;
    size_t before = arena->used;
    fn->blocks = ta_allocate(arena, fn->count * sizeof *fn->blocks, _Alignof(ta_numeric_block *));
    if (fn->blocks == NULL) return;
    ta_zero(fn->blocks, fn->count * sizeof *fn->blocks);
    /* A branch may enter the middle of a previously prepared sequence.
     * Prepare entries once at forward/backward targets and raw-code exits. */
    bool have_space = true;
    for (uint32_t i = 0; i < fn->count; ++i) {
        ta_instruction *op = &fn->instructions[i];
        if (op->opcode == TA_OP_BR_TABLE)
            for (uint32_t k = 0; k <= op->argument; ++k) fn->instructions[op->jumps[k].target].block_entry = true;
        if (op->opcode == TA_OP_IF || op->opcode == TA_OP_ELSE || op->opcode == TA_OP_BR || op->opcode == TA_OP_BR_IF)
            fn->instructions[op->target].block_entry = true;
        if ((op->opcode == TA_OP_IF || op->opcode == TA_OP_BR_IF) && i + 1 < fn->count)
            fn->instructions[i + 1].block_entry = true;
        if (op->opcode == TA_OP_BR && op->carries_value && !op->trims_stack &&
            fn->instructions[op->target].opcode == TA_OP_LOCAL_SET)
            fn->instructions[op->target + 1].block_entry = true;
    }
    uint32_t covered = 0;
    for (uint32_t i = 0; i < fn->count; ++i) {
        if (i < covered && !fn->instructions[i].block_entry) continue;
        ta_block_builder block = {.taken = TA_NO_TARGET};
        uint32_t previous = pool.count;
        if (!ta_prepare_block(fn, i, &pool, &block)) {
            pool.count = previous;
            continue;
        }
        size_t bytes = block.count * sizeof block.ops[0];
        ta_numeric_block *compiled = ta_allocate(arena, sizeof *compiled + bytes + (block.selects ? block.count : 0), _Alignof(ta_numeric_block));
        if (compiled == NULL) { have_space = false; break; }
        compiled->next = block.next;
        compiled->taken = block.taken;
        compiled->cost = block.cost;
        compiled->condition = block.condition;
        compiled->branch_on_zero = block.branch_on_zero;
        compiled->extended = block.extended;
        compiled->write_operand = block.write_operand;
        compiled->count = (uint8_t)block.count;
        ta_copy(compiled->operations, block.ops, bytes);
        if (block.selects) ta_copy(compiled->operations + block.count, block.alternatives, block.count);
        fn->blocks[i] = compiled;
        if (block.linear_end > covered) covered = block.linear_end;
    }
    double *constants = ta_allocate(arena, pool.count * sizeof(double), _Alignof(double));
    if (!have_space || constants == NULL) {
        arena->used = before;
        fn->blocks = NULL;
        return;
    }
    ta_copy(constants, pool.values, pool.count * sizeof(double));
    fn->constants = constants;
    fn->constant_count = pool.count;
}

static uint32_t ta_label_destination(const ta_validation *state, uint32_t opening)
{
    if (opening == TA_NO_TARGET) return state->count - 1;
    const ta_instruction *label = &state->instructions[opening];
    return label->opcode == TA_OP_LOOP ? opening + 1 : label->block_end;
}

static bool ta_decode_body(ta_input *input, ta_validation *state, ta_arena *arena)
{
    ta_prepared_function *function = state->function;
    function->local_count = function->type->count;
    ta_copy(function->local_types, function->type->arguments, function->type->count);
    uint32_t runs = ta_unsigned(input);
    if (runs > TA_MAX_LOCALS) return false;
    for (uint32_t run = 0; run < runs; ++run) {
        uint32_t count = ta_unsigned(input);
        uint8_t type = ta_byte(input);
        if (!ta_value_type(type) || count > TA_MAX_LOCALS - function->local_count) return false;
        while (count-- != 0) function->local_types[function->local_count++] = type;
    }
    if (input->failed) return false;
    size_t capacity = input->bytes.length - input->position;
    if (capacity > UINT32_MAX || capacity > SIZE_MAX / sizeof(ta_instruction)) return false;
    size_t mark = arena->used;
    state->instructions = ta_allocate(arena, capacity * sizeof(ta_instruction), _Alignof(ta_instruction));
    if (state->instructions == NULL) return false;
    state->jump_top = (uint8_t *)(state->instructions + capacity);
    state->control_count = 1;
    state->control[0].result = function->type->result;
    while (state->control_count != 0)
        if (!ta_decode_instruction(input, state, arena)) return false;
    for (uint32_t index = 0; index < state->count; ++index) {
        ta_instruction *instruction = &state->instructions[index];
        if (instruction->opcode == TA_OP_BR || instruction->opcode == TA_OP_BR_IF)
            instruction->target = ta_label_destination(state, instruction->target);
    }
    /* Resolve jump destinations once. Pack the temporary tables in address
     * order so a forward copy also works when the two regions overlap. */
    ta_jump *packed_jumps = (ta_jump *)(void *)(state->instructions + state->count);
    size_t jump_bytes = (size_t)((uint8_t *)(state->instructions + capacity) - state->jump_top);
    if (jump_bytes) for (uint32_t i = state->count; i; --i) {
        ta_instruction *op = &state->instructions[i - 1];
        if (op->opcode != TA_OP_BR_TABLE) continue;
        for (uint32_t j = 0; j <= op->argument; ++j) {
            ta_jump dest = op->jumps[j];
            dest.target = ta_label_destination(state, dest.target);
            state->instructions[dest.target].block_entry = true;
            packed_jumps[j] = dest;
        }
        op->jumps = packed_jumps;
        packed_jumps += (size_t)op->argument + 1;
    }
    if (function->handler_count) {
        ta_handler *packed = (ta_handler *)(void *)packed_jumps;
        ta_copy(packed, function->handlers, function->handler_count * sizeof *packed);
        function->handlers = packed;
        for (uint32_t i = 0; i < function->handler_count; ++i) {
            packed[i].target = ta_label_destination(state, packed[i].target);
            state->instructions[packed[i].target].block_entry = true;
        }
    }
    arena->used -= (capacity - state->count) * sizeof(ta_instruction) - jump_bytes;
    if (arena->used < mark) return false;
    function->count = state->count;
    function->instructions = state->instructions;
    return input->position == input->bytes.length;
}

static bool ta_decode_code(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (module->function_count < module->import_count || count != module->function_count - module->import_count)
        return false;
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        uint32_t length = ta_unsigned(input);
        ta_input body = {ta_slice(input, length), 0, false};
        ta_validation state = {.module = module, .function = &module->functions[index]};
        if (input->failed || !ta_decode_body(&body, &state, arena)) return false;
    }
    return true;
}

static bool ta_bind_coercion_records(ta_tinyscript_module *module)
{
    ta_input records = {module->coercion_records, 0, false};
    uint32_t count = ta_unsigned(&records);
    if (!module->dispatch || count > module->import_count) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t slot = ta_unsigned(&records), target = ta_unsigned(&records);
        if (records.failed || slot >= module->import_count || target <= module->import_count || target > module->function_count)
            return false;
        ta_prepared_function *import = &module->functions[slot];
        const ta_type *type = module->functions[target - 1].type;
        if (import->coercion || !ta_intrinsics[module->imports[slot]].coerce_mask || type->result != import->type->result ||
            !ta_equal((ta_bytes){type->arguments, type->count}, (ta_bytes){import->type->arguments, import->type->count}))
            return false;
        import->coercion = target;
    }
    return !records.failed && records.position == records.bytes.length;
}

static bool ta_bind_abi_records(ta_tinyscript_module *module)
{
    ta_input records = {module->abi_records, 0, false};
    uint32_t count = ta_unsigned(&records);
    if (count == 0 || count > module->function_count - module->import_count) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t index = ta_unsigned(&records);
        if (index < module->import_count || index >= module->function_count) return false;
        ta_prepared_function *fn = &module->functions[index];
        ta_bytes signature = ta_slice(&records, 1u + fn->type->count);
        if (records.failed || fn->source_signature != NULL || fn->name.length == 0 ||
            ta_export_carriers[signature.data[0]] != fn->type->result) return false;
        for (uint32_t arg = 0; arg < fn->type->count; ++arg)
            if (ta_export_carriers[signature.data[arg + 1]] != fn->type->arguments[arg]) return false;
        fn->source_signature = signature.data;
    }
    return !records.failed && records.position == records.bytes.length;
}

/* Earlier Tinyscript images used a fixed import list and had no ABI
 * section. Only that layout implies the legacy boolean and input conventions. */
static bool ta_bind_callables(ta_tinyscript_module *module)
{
    ta_input entries = {module->callable_records, 0, false};
    while (entries.position < entries.bytes.length) {
        uint32_t slot = ta_unsigned(&entries);
        uint8_t kind = ta_byte(&entries);
        uint32_t arity = ta_unsigned(&entries), offset = ta_unsigned(&entries);
        if (entries.failed || !module->table_count || slot < TA_FIRST_GUEST_SLOT ||
            slot >= module->tables[0].length || (kind < TA_JS_CALLABLE || kind > TA_JS_DERIVED) ||
            arity > TA_SOURCE_PARAMETERS || offset > module->data.length || module->data.length - offset < 4)
            return false;
        const uint8_t *p = module->data.data + offset;
        uint32_t units = p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint32_t ref = module->tables[0].slots[slot];
        if (units > (module->data.length - offset - 4) / 2 || ref <= module->import_count ||
            ref > module->function_count || module->functions[ref - 1].callable_kind) return false;
        ta_prepared_function *fn = &module->functions[ref - 1];
        fn->callable_kind = kind;
        fn->source_arity = (uint8_t)arity;
        fn->name_offset = offset;
    }
    return true;
}

static bool ta_bind_source_text(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->source_records.length) return true;
    if (!module->table_count) return false;
    const ta_funcref_table *table = &module->tables[0];
    if (table->length > (arena->capacity - arena->used) / sizeof(ta_bytes)) return false;
    module->source_text = ta_allocate(arena, table->length * sizeof(ta_bytes), _Alignof(ta_bytes));
    if (!module->source_text) return false;
    ta_zero(module->source_text, table->length * sizeof(ta_bytes));
    ta_input entries = {module->source_records, 0, false};
    while (entries.position < entries.bytes.length) {
        ta_bytes source = ta_read_name(&entries);
        uint32_t count = ta_unsigned(&entries);
        if (!count || count > table->length) return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t slot = ta_unsigned(&entries), start = ta_unsigned(&entries), end = ta_unsigned(&entries);
            if (entries.failed || slot < TA_FIRST_GUEST_SLOT || slot >= table->length || !table->slots[slot] ||
                !module->functions[table->slots[slot]-1].callable_kind || module->source_text[slot].data ||
                end <= start || end > source.length || (source.data[start] & 0xc0) == 0x80 ||
                (end < source.length && (source.data[end] & 0xc0) == 0x80)) return false;
            module->source_text[slot] = (ta_bytes){source.data + start, end - start};
        }
    }
    return !entries.failed;
}

static bool ta_finish_abi(ta_tinyscript_module *module)
{
    if (module->array_visitor) {
        uint32_t i = module->array_visitor - 1;
        if (i < module->import_count || i >= module->function_count) return false;
        const ta_type *signature = module->functions[i].type;
        const uint8_t args[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN, TA_NUMBER};
        if (signature->result != TA_I64 || !ta_equal((ta_bytes){args,sizeof args}, (ta_bytes){signature->arguments, signature->count})) return false;
    }
    if (!ta_bind_callables(module)) return false;
    if (module->dispatch) {
        if (module->dispatch <= module->import_count || module->dispatch > module->function_count) return false;
        const ta_type *type = module->functions[module->dispatch - 1].type;
        if (type->result != TA_I64 || type->count < 3 || type->count > TA_SOURCE_PARAMETERS + 3 ||
            type->arguments[type->count - 1] != TA_BOOLEAN) return false;
        for (unsigned i = 0; i + 1 < type->count; ++i) if (type->arguments[i] != TA_I64) return false;
    }
    if (module->definition_driver) {
        if (module->definition_driver <= module->import_count || module->definition_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->definition_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN};
        if (type->result != TA_I64 || !ta_equal((ta_bytes){type->arguments, type->count},
                                                (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->own_value_driver) {
        if (module->own_value_driver <= module->import_count || module->own_value_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->own_value_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_BOOLEAN, TA_BOOLEAN, TA_BOOLEAN};
        if (type->result != TA_VOID || !ta_equal((ta_bytes){type->arguments, type->count},
                                                 (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->iterable_driver) {
        if (module->iterable_driver <= module->import_count || module->iterable_driver > module->function_count) return false;
        const ta_type *type = module->functions[module->iterable_driver - 1].type;
        static const uint8_t arguments[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN};
        if (type->result != TA_I64 || !ta_equal((ta_bytes){type->arguments, type->count},
                                                (ta_bytes){arguments, sizeof arguments})) return false;
    }
    if (module->coercion_records.data && !ta_bind_coercion_records(module)) return false;
    if (module->explicit_abi) {
        if (module->abi_records.length != 0 && !ta_bind_abi_records(module)) return false;
        module->scalar_abi = true;
        return !module->input_memory || (module->memory_exported && module->pages == 2 &&
                                         module->data.length <= TA_INPUT_ADDRESS);
    }
    enum { legacy_base = 6, legacy_bigint = 13 };
    if (module->import_count != legacy_base && module->import_count != legacy_bigint) return true;
    for (uint32_t index = 0; index < module->import_count; ++index)
        if (module->imports[index] != index) return true;
    module->scalar_abi = true;
    if (module->memory_exported && module->import_count == legacy_base &&
        (module->pages != 2 || module->data.length > TA_INPUT_ADDRESS)) return false;
    module->input_memory = module->memory_exported && module->pages == 2 && module->data.length <= TA_INPUT_ADDRESS;
    return true;
}

static bool ta_custom_section(ta_input *section, ta_tinyscript_module *module)
{
    ta_bytes name = ta_read_name(section);
    if (section->failed) return false;
    if (ta_equal(name, ta_text("tinyscript.array-visitor"))) {
        if (module->array_visitor || ta_byte(section) != 1) return false;
        uint32_t index = ta_unsigned(section);
        if (index == UINT32_MAX) return false;
        module->array_visitor = index + 1;
        return !section->failed && section->position == section->bytes.length;
    }
    if (ta_equal(name, ta_text("tinyscript.sources"))) {
        if (module->source_records.data || ta_byte(section) != 1) return false;
        module->source_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed;
    }
    if (ta_equal(name, ta_text("tinyscript.coercion"))) {
        if (module->coercion_records.data || ta_byte(section) != 1) return false;
        module->coercion_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed;
    }
    if (ta_equal(name, ta_text("tinyscript.dispatch"))) {
        uint8_t version = ta_byte(section);
        if (module->dispatch || version < 1 || version > 4) return false;
        module->dispatch = ta_unsigned(section);
        if (version >= 2) {
            module->definition_driver = ta_unsigned(section);
            if (!module->definition_driver) return false;
        }
        if (version >= 3) {
            module->own_value_driver = ta_unsigned(section);
            if (!module->own_value_driver) return false;
        }
        if (version >= 4) {
            module->iterable_driver = ta_unsigned(section);
            if (!module->iterable_driver) return false;
        }
        return !section->failed && module->dispatch && section->position == section->bytes.length;
    }
    if (ta_equal(name, ta_text("tinyscript.layouts"))) {
        if (module->layout_records.data || ta_byte(section) != 1) return false;
        module->layout_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->layout_records.length != 0;
    }
    if (ta_equal(name, ta_text("tinyscript.functions"))) {
        if (module->callable_records.data || ta_byte(section) != 1) return false;
        module->callable_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->callable_records.length != 0;
    }
    if (!ta_equal(name, ta_text("tinyscript.abi"))) return true;
    uint8_t version = ta_byte(section);
    if (module->explicit_abi || (version != 1 && version != 2)) return false;
    uint8_t input = ta_byte(section);
    if (version == 2) {
        module->abi_records = ta_slice(section, section->bytes.length - section->position);
        if (module->abi_records.length == 0) return false;
    }
    if (input > 1 || section->failed || section->position != section->bytes.length) return false;
    module->explicit_abi = true;
    module->input_memory = input != 0;
    return true;
}

/* Active segments initialize in source order. Keep the compiler's ordinary
 * single segment at zero as a direct view into the immutable artifact. */
static bool ta_decode_data(ta_input *section, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(section);
    if (!count) return !section->failed;
    if (!module->memory_declared || count > (section->bytes.length - section->position) / 5 ||
        count > (arena->capacity - arena->used) / sizeof(ta_data_segment)) return false;
    ta_data_segment *segments = ta_allocate(arena, count * sizeof *segments, _Alignof(ta_data_segment));
    if (!segments) return false;
    module->segments = segments;
    module->segment_count = count;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t flags = ta_unsigned(section);
        if (flags != 0 && (flags != 2 || ta_unsigned(section) != 0)) return false;
        if (ta_byte(section) != TA_OP_I32_CONST) return false;
        uint32_t offset = (uint32_t)ta_signed(section);
        if (ta_byte(section) != TA_OP_END) return false;
        uint32_t length = ta_unsigned(section);
        ta_bytes bytes = ta_slice(section, length);
        uint64_t limit = (uint64_t)module->pages * TA_PAGE_BYTES;
        if (section->failed || offset > limit || bytes.length > limit - offset) return false;
        segments[i] = (ta_data_segment){offset, bytes};
    }
    if (count == 1 && segments[0].offset == 0) module->data = segments[0].bytes;
    return true;
}

static bool ta_decode_globals(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (count > (input->bytes.length - input->position) / 5 ||
        count > (arena->capacity - arena->used) / sizeof(ta_global)) return false;
    module->global_count = count;
    module->globals = ta_allocate(arena, (size_t)count * sizeof(ta_global), _Alignof(ta_global));
    if (count && !module->globals) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t type = ta_byte(input), writable = ta_byte(input), op = ta_byte(input);
        if (!ta_value_type(type) || writable > 1 || op != TA_OP_I32_CONST + (TA_BOOLEAN - type)) return false;
        ta_binary64 value = {0};
        switch (type) {
            case TA_BOOLEAN: value.number = ta_signed(input); break;
            case TA_I64: value.bits = ta_signed64(input); break;
            case TA_F32:
                for (unsigned j = 0; j < 4; ++j) value.bits |= (uint32_t)ta_byte(input) << (j * 8);
                break;
            case TA_NUMBER: value.number = ta_double(input); break;
            default: return false;
        }
        if (ta_byte(input) != TA_OP_END || input->failed) return false;
        module->globals[i] = (ta_global){value, writable ? ++module->mutable_globals : 0, type};
    }
    return !input->failed;
}

static bool ta_prepare_layouts(ta_tinyscript_module *, ta_arena *);

static bool ta_decode_module(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    if (!ta_equal(ta_slice(input, sizeof header), (ta_bytes){header, sizeof header})) return false;
    uint8_t last_section = 0;
    bool code = false;
    while (input->position < input->bytes.length) {
        uint8_t kind = ta_byte(input);
        uint32_t length = ta_unsigned(input);
        ta_input section = {ta_slice(input, length), 0, false};
        if (input->failed) return false;
        if (kind == 0) {
            if (!ta_custom_section(&section, module)) return false;
            continue;
        }
        /* The standard places exception tags between the memory and global sections. */
        unsigned order = kind == 13 ? 6u : kind >= 6 ? (unsigned)kind + 1 : kind;
        if (order <= last_section) return false;
        last_section = (uint8_t)order;
        switch (kind) {
            case 1: if (!ta_decode_types(&section, module, arena)) return false; break;
            case 2: if (!ta_decode_imports(&section, module)) return false; break;
            case 3: if (!ta_decode_functions(&section, module)) return false; break;
            case 4: if (!ta_decode_tables(&section, module, arena)) return false; break;
            case 5: {
                uint32_t memories = ta_unsigned(&section);
                if (memories > 1) return false;
                if (memories == 0) break;
                module->memory_declared = true;
                uint32_t flags = ta_unsigned(&section);
                if (flags > 1) return false;
                module->pages = ta_unsigned(&section);
                module->maximum_pages = flags == 1 ? ta_unsigned(&section) : 65536;
                if (module->pages > module->maximum_pages || module->maximum_pages > 65536) return false;
                break;
            }
            case 13: {
                uint32_t count = ta_unsigned(&section);
                if (count > (section.bytes.length - section.position) / 2 ||
                    count > (arena->capacity - arena->used) / sizeof *module->tags) return false;
                module->tag_count = count;
                module->tags = ta_allocate(arena, count * sizeof *module->tags, _Alignof(const ta_type *));
                if (count && !module->tags) return false;
                for (uint32_t i = 0; i < count; ++i) {
                    if (ta_byte(&section) != 0) return false;
                    uint32_t type = ta_unsigned(&section);
                    if (type >= module->type_count || module->types[type].result != TA_VOID) return false;
                    module->tags[i] = &module->types[type];
                }
                break;
            }
            case 6: if (!ta_decode_globals(&section, module, arena)) return false; break;
            case 7: if (!ta_decode_exports(&section, module)) return false; break;
            case 8: {
                uint32_t start = ta_unsigned(&section);
                if (start < module->import_count || start >= module->function_count) return false;
                const ta_type *type = module->functions[start].type;
                if (type->count || type->result != TA_VOID) return false;
                module->start_function = start + 1;
                break;
            }
            case 9: if (!ta_decode_elements(&section, module)) return false; break;
            case 10:
                if (!ta_decode_code(&section, module, arena)) return false;
                code = true;
                break;
            case 11: if (!ta_decode_data(&section, module, arena)) return false; break;
            default: return false;
        }
        if (section.failed || section.position != section.bytes.length) return false;
    }
    return (code || module->function_count == module->import_count) && !input->failed && ta_finish_abi(module) &&
        ta_bind_source_text(module, arena) && ta_prepare_layouts(module, arena);
}

ta_tinyscript_status ta_tinyscript_prepare(const ta_tinyscript_prepare_request *request,
                                          ta_tinyscript_prepare_result *result)
{
    if (request == NULL || result == NULL || request->image.data == NULL ||
        request->workspace.data == NULL) return TA_TINYSCRIPT_INVALID;
    *result = (ta_tinyscript_prepare_result){0};
    ta_arena arena = {request->workspace.data, request->workspace.capacity, 0};
    ta_tinyscript_module *module = ta_allocate(&arena, sizeof *module, _Alignof(ta_tinyscript_module));
    if (module == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(module, sizeof *module);
    ta_input image = {request->image, 0, false};
    if (!ta_decode_module(&image, module, &arena)) {
        result->diagnostic = (ta_tinyscript_diagnostic){"invalid or unsupported WebAssembly image", 0, (uint32_t)image.position};
        return TA_TINYSCRIPT_INVALID;
    }
    for (uint32_t i = module->import_count; i < module->function_count; ++i)
        module->functions[i].return_table = ta_return_table(&module->functions[i]);
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        ta_prepared_function *fn = &module->functions[i];
        for (uint32_t j = 0; j < fn->count; ++j) {
            ta_instruction *op = &fn->instructions[j];
            /* This common NaN-boxing expression has one input and no effects.
             * Keep the four decoded instructions addressable for fuel yields. */
            if (fn->count - j >= 4 && (op->opcode == TA_OP_LOCAL_GET || op->opcode == TA_OP_I32_CONST) &&
                op[1].opcode == TA_OP_I64_EXTEND_I32_U && op[2].opcode == TA_OP_I64_CONST &&
                op[3].opcode == TA_OP_I64_OR) op->packs_word = true;
            if (op->opcode == TA_OP_CALL && module->functions[op->argument].return_table) {
                op->register_opcode = TA_REG_LOOKUP_RETURN;
                op->block_end = module->functions[op->argument].return_table + 3;
            }
        }
        ta_prepare_regions(fn, &arena);
    }
    result->module = module;
    return TA_TINYSCRIPT_OK;
}

static bool ta_start_frame(ta_tinyscript_invocation *invocation, const ta_prepared_function *function)
{
    if (invocation->frame_count == TA_FRAME_DEPTH || invocation->value_count < function->type->count)
        return false;
    ta_frame *frame = &invocation->frames[invocation->frame_count++];
    frame->function = function;
    frame->position = 0;
    frame->truth_result = false;
    frame->return_saved = false;
    invocation->value_count -= function->type->count;
    frame->value_base = invocation->value_count;
    ta_copy(frame->locals, invocation->values + frame->value_base, function->type->count * sizeof(double));
    ta_zero(frame->locals + function->type->count,
            (function->local_count - function->type->count) * sizeof(double));
    if (function->constant_count != 0)
        ta_copy(frame->locals + function->local_count + TA_REGION_OPERATIONS, function->constants,
                function->constant_count * sizeof(double));
    return true;
}

/* Prepare the requested export underneath the start frame. Fuel and effect
 * handling work normally during initialization. Its first instruction can
 * run only after the start function has returned successfully. */
static bool ta_enter_export(ta_tinyscript_invocation *state, const ta_prepared_function *fn)
{
    if (fn && !ta_start_frame(state, fn)) return false;
    if (state->module->start_function && !state->started) {
        state->started = true;
        state->initializing = state->frame_count + 1;
        return ta_start_frame(state, &state->module->functions[state->module->start_function - 1]);
    }
    if (!fn) state->status = TA_TINYSCRIPT_DONE;
    return true;
}

static ta_tinyscript_status ta_import_value(ta_tinyscript_invocation *state, uint8_t expected,
                                            const ta_tinyscript_value *value);

typedef struct {
    const ta_tinyscript_module *module;
    const ta_tinyscript_invoke_request *request;
    bool typed, program;
} ta_invocation_call;

static const ta_prepared_function *ta_find_export(const ta_tinyscript_module *module, ta_bytes name)
{
    if (!name.data || !name.length) return NULL;
    for (uint32_t i = module->import_count; i < module->function_count; ++i)
        if (ta_equal(module->functions[i].name, name)) return &module->functions[i];
    return NULL;
}

/* Logical page zero occupies the last page of the caller's workspace.
 * Growing toward the heap leaves existing guest bytes in place. Only the
 * table of stable handle IDs, if present, moves below the new pages. */
static uint8_t *ta_linear_address(const ta_tinyscript_invocation *state, uint64_t address)
{
    size_t page = (size_t)(address / TA_PAGE_BYTES);
    return state->workspace_end - (page + 1) * TA_PAGE_BYTES + address % TA_PAGE_BYTES;
}

static bool ta_grow_memory(ta_tinyscript_invocation *state, uint32_t delta)
{
    if (delta > state->module->maximum_pages - state->pages) return false;
    if (delta && state->module->memory_writable) {
        size_t free = state->managed.capacity - state->managed.used;
        if (delta > free / TA_PAGE_BYTES) return false;
        size_t bytes = (size_t)delta * TA_PAGE_BYTES;
        size_t handles = state->object_count * sizeof *state->objects;
        uint8_t *end = (uint8_t *)state->objects;
        ta_copy(end - bytes - handles, end - handles, handles);
        ta_zero(end - bytes, bytes);
        state->objects = (ta_object *)(end - bytes);
        state->managed.capacity -= bytes;
    }
    state->pages += delta;
    return true;
}

static void ta_linear_copy(ta_tinyscript_invocation *state, uint64_t address, ta_bytes data)
{
    while (data.length) {
        size_t n = TA_PAGE_BYTES - (size_t)(address % TA_PAGE_BYTES);
        if (n > data.length) n = data.length;
        ta_copy(ta_linear_address(state, address), data.data, n);
        data.data += n;
        data.length -= n;
        address += n;
    }
}

static ta_tinyscript_status ta_open_state(const ta_tinyscript_realm_request *request, ta_bytes input,
                                          ta_tinyscript_invocation **invocation)
{
    const ta_tinyscript_module *module = request->module;
    ta_buffer workspace = request->workspace;
    uint32_t slot_count = request->slot_count;
    ta_arena arena = {workspace.data, workspace.capacity, 0};
    ta_tinyscript_invocation *state = ta_allocate(&arena, sizeof *state, _Alignof(ta_tinyscript_invocation));
    if (state == NULL) return TA_TINYSCRIPT_LIMIT;
    if (slot_count > (arena.capacity - arena.used) / sizeof *state->slots) return TA_TINYSCRIPT_LIMIT;
    ta_zero(state, offsetof(ta_tinyscript_invocation, frames));
    state->slots = ta_allocate(&arena, slot_count * sizeof *state->slots, _Alignof(ta_binary64));
    if (!state->slots) return TA_TINYSCRIPT_LIMIT;
    state->slot_count = slot_count;
    for (uint32_t i = 0; i < slot_count; ++i) state->slots[i].bits = ta_tag_prefix(TA_VOID);
    if (module->mutable_globals) {
        if (module->mutable_globals > (arena.capacity - arena.used) / sizeof *state->globals) return TA_TINYSCRIPT_LIMIT;
        state->globals = ta_allocate(&arena, module->mutable_globals * sizeof *state->globals, _Alignof(ta_binary64));
        if (!state->globals) return TA_TINYSCRIPT_LIMIT;
        for (uint32_t i = 0; i < module->global_count; ++i) {
            const ta_global *global = &module->globals[i];
            if (global->slot) state->globals[global->slot - 1] = global->initial;
        }
    }
    state->module = module;
    state->result_type = TA_VOID;
    state->status = TA_TINYSCRIPT_OK;
    state->next_request = 1;
    state->resume_kind = TA_TINYSCRIPT_NEXT;
    uintptr_t end = (uintptr_t)(arena.data + arena.capacity);
    size_t padding = end % _Alignof(ta_object);
    if (padding > arena.capacity - arena.used) return TA_TINYSCRIPT_LIMIT;
    state->managed = (ta_arena){arena.data + arena.used, arena.capacity - arena.used - padding, 0};
    state->objects = (ta_object *)(end - padding);
    state->collect_below = module->explicit_abi ? state->managed.capacity / 2 : 0;
    ta_zero(state->layout_fields, sizeof state->layout_fields);
    for (unsigned i = 0; i < TA_FIELD_CACHE_SIZE; ++i) state->fields[i].object = 0;
    for (unsigned i = 0; i < 32; ++i) state->image_keys[i].name = -1;
    state->input = input.data ? input : ta_text("undefined");
    state->workspace_end = (uint8_t *)state->objects;
    if (!ta_grow_memory(state, module->pages)) return TA_TINYSCRIPT_LIMIT;
    if (module->memory_writable) {
        for (uint32_t i = 0; i < module->segment_count; ++i)
            ta_linear_copy(state, module->segments[i].offset, module->segments[i].bytes);
        if (module->input_memory) {
            uint8_t length[4];
            for (unsigned i = 0; i < 4; ++i) length[i] = (uint8_t)(state->input.length >> (8 * i));
            ta_linear_copy(state, TA_INPUT_ADDRESS, (ta_bytes){length, 4});
            ta_linear_copy(state, TA_INPUT_ADDRESS + 4, state->input);
        }
    }
    *invocation = state;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_open_realm(const ta_tinyscript_realm_request *request,
                                              ta_tinyscript_invocation **realm)
{
    if (!realm) return TA_TINYSCRIPT_INVALID;
    *realm = NULL;
    if (!request || !request->module || !request->workspace.data) return TA_TINYSCRIPT_INVALID;
    if (!request->module->explicit_abi) return TA_TINYSCRIPT_UNSUPPORTED;
    return ta_open_state(request, (ta_bytes){0}, realm);
}

static ta_tinyscript_status ta_invoke(ta_invocation_call arguments, ta_tinyscript_invocation **invocation)
{
    if (invocation == NULL) return TA_TINYSCRIPT_INVALID;
    *invocation = NULL;
    const ta_tinyscript_module *module = arguments.module;
    const ta_tinyscript_invoke_request *request = arguments.request;
    if (module == NULL || request == NULL ||
        request->workspace.data == NULL || (!request->name.length && !arguments.program) ||
        (request->name.length && !request->name.data) ||
        (arguments.typed && request->arguments != NULL) ||
        (!arguments.typed && request->values != NULL) ||
        (request->argument_count != 0 && request->arguments == NULL && request->values == NULL) ||
        (request->input.length != 0 && request->input.data == NULL) ||
        request->input.length > TA_PAGE_BYTES - 4 ||
        (request->cli_argument_count != 0 && request->cli_arguments == NULL)) return TA_TINYSCRIPT_INVALID;
    const ta_prepared_function *function = ta_find_export(module, request->name);
    if ((!function && !arguments.program) || (function && function->type->count != request->argument_count)) return TA_TINYSCRIPT_INVALID;
    if (!arguments.typed) {
        /* Source-tagged dynamic results can expose their scalar Number payload
         * or be read through read_result. Raw wasm i64 is a distinct ABI. */
        bool tagged_result = function->source_signature && function->source_signature[0] == TA_DYNAMIC;
        if (function->source_signature) {
            if (!tagged_result) return TA_TINYSCRIPT_UNSUPPORTED;
            for (uint32_t i = 0; i < function->type->count; ++i)
                if (function->source_signature[i + 1] != function->type->arguments[i]) return TA_TINYSCRIPT_UNSUPPORTED;
        }
        if (function->type->result == TA_I64 && !tagged_result) return TA_TINYSCRIPT_UNSUPPORTED;
        for (uint32_t i = 0; i < function->type->count; ++i)
            if (function->type->arguments[i] == TA_I64) return TA_TINYSCRIPT_UNSUPPORTED;
    }
    for (uint32_t index = 0; index < request->cli_argument_count; ++index) {
        ta_bytes argument = request->cli_arguments[index];
        if (argument.length != 0 && argument.data == NULL) return TA_TINYSCRIPT_INVALID;
    }
    ta_tinyscript_invocation *state;
    ta_tinyscript_status init = ta_open_state(
        &(ta_tinyscript_realm_request){.module = module, .workspace = request->workspace}, request->input, &state);
    if (init != TA_TINYSCRIPT_OK) return init;
    state->status = TA_TINYSCRIPT_YIELD;
    if (function) state->result_type = function->source_signature ? function->source_signature[0] : function->type->result;
    state->cli_arguments = (ta_wire_join){request->cli_arguments, request->cli_argument_count};
    for (uint32_t index = 0; index < request->argument_count; ++index) {
        if (arguments.typed) {
            uint8_t type = function->source_signature == NULL ? function->type->arguments[index] : function->source_signature[index + 1];
            ta_tinyscript_status status = ta_import_value(state, type, &request->values[index]);
            if (status != TA_TINYSCRIPT_OK) return status;
            continue;
        }
        double value = request->arguments[index];
        if (function->type->arguments[index] == TA_BOOLEAN) {
            if (module->scalar_abi && value != 0 && value != 1) return TA_TINYSCRIPT_INVALID;
            if (!(value >= INT32_MIN && value <= INT32_MAX) || (double)(int32_t)value != value)
                return TA_TINYSCRIPT_INVALID;
            value = (double)(int32_t)value; /* An i32 has only one zero. */
        }
        if (function->type->arguments[index] == TA_F32) state->values[state->value_count++].bits = ta_demote_f64(value);
        else state->values[state->value_count++].number = value;
    }
    if (!ta_enter_export(state, function)) return TA_TINYSCRIPT_LIMIT;
    *invocation = state;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_start_program(const ta_tinyscript_module *module,
                                                const ta_tinyscript_invoke_request *request,
                                                ta_tinyscript_invocation **invocation)
{
    if (request && request->argument_count) {
        if (invocation) *invocation = NULL;
        return TA_TINYSCRIPT_INVALID;
    }
    return ta_invoke((ta_invocation_call){.module = module, .request = request, .typed = true, .program = true}, invocation);
}

ta_tinyscript_status ta_tinyscript_invoke(const ta_tinyscript_module *module,
                                         const ta_tinyscript_invoke_request *request,
                                         ta_tinyscript_invocation **invocation)
{
    return ta_invoke((ta_invocation_call){.module = module, .request = request}, invocation);
}

ta_tinyscript_status ta_tinyscript_invoke_values(const ta_tinyscript_module *module,
                                                const ta_tinyscript_invoke_request *request,
                                                ta_tinyscript_invocation **invocation)
{
    return ta_invoke((ta_invocation_call){.module = module, .request = request, .typed = true}, invocation);
}

static double ta_pop(ta_tinyscript_invocation *invocation)
{
    return invocation->values[--invocation->value_count].number;
}

static bool ta_push_slot(ta_tinyscript_invocation *invocation, ta_binary64 value)
{
    if (invocation->value_count == TA_VALUE_DEPTH) {
        invocation->status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    invocation->values[invocation->value_count++] = value;
    return true;
}

static bool ta_push(ta_tinyscript_invocation *invocation, double value)
{
    return ta_push_slot(invocation, (ta_binary64){.number = value});
}

static bool ta_runtime_error(ta_tinyscript_invocation *invocation, ta_tinyscript_status status)
{
    invocation->status = status;
    return false;
}

/* Return through C helpers before transferring guest control. A caller of
 * a failed conversion must never resume midway through the old operation. */
static bool ta_language_error(ta_tinyscript_invocation *state, unsigned kind, const char *message)
{
    state->pending_error = kind;
    state->error_message = message;
    return false;
}

static ta_object *ta_object_at(const ta_tinyscript_invocation *state, double id, ta_object_kind kind)
{
    if (!(id >= 1 && id <= state->object_count) || (uint32_t)id != id) return NULL;
    ta_object *slot = state->objects - (uint32_t)id;
    return slot->kind == kind ? slot : NULL;
}

static const ta_bigint *ta_bigint_at(const ta_tinyscript_invocation *state, double id)
{
    const ta_object *slot = ta_object_at(state, id, TA_OBJECT_BIGINT);
    return slot ? slot->value.bigint : NULL;
}

static bool ta_store_object(ta_tinyscript_invocation *invocation, ta_object object)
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

static bool ta_managed_store(ta_tinyscript_invocation *invocation, const ta_bigint *value)
{
    if (value == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    return ta_store_object(invocation, (ta_object){.kind = TA_OBJECT_BIGINT, .value.bigint = value});
}

static ta_tinyscript_status ta_import_concrete_value(ta_tinyscript_invocation *state, uint8_t expected,
                                            const ta_tinyscript_value *value)
{
    if (value->bytes.length != 0 && value->bytes.data == NULL) return TA_TINYSCRIPT_INVALID;
    double scalar = 0;
    switch (expected) {
        case TA_F32:
            if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE) return TA_TINYSCRIPT_INVALID;
            return ta_push_slot(state, (ta_binary64){.bits = ta_demote_f64(value->number)}) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        case TA_I64: {
            if (value->kind != TA_TINYSCRIPT_I64_VALUE || value->bytes.length != 8) return TA_TINYSCRIPT_INVALID;
            uint64_t bits = 0;
            for (unsigned i = 0; i < 8; ++i) bits |= (uint64_t)value->bytes.data[i] << (8 * i);
            return ta_push_slot(state, (ta_binary64){.bits = bits}) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        }
        case TA_NUMBER:
            if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE) return TA_TINYSCRIPT_INVALID;
            scalar = value->number;
            break;
        case TA_BOOLEAN:
            scalar = value->number;
            if (state->module->scalar_abi) {
                if (value->kind != TA_TINYSCRIPT_BOOLEAN_VALUE || (scalar != 0 && scalar != 1))
                    return TA_TINYSCRIPT_INVALID;
            } else if (value->kind != TA_TINYSCRIPT_NUMBER_VALUE || !(scalar >= INT32_MIN && scalar <= INT32_MAX) ||
                       (double)(int32_t)scalar != scalar) return TA_TINYSCRIPT_INVALID;
            scalar = (double)(int32_t)scalar;
            break;
        case TA_NULL:
            if (value->kind != TA_TINYSCRIPT_NULL_VALUE) return TA_TINYSCRIPT_INVALID;
            scalar = 0;
            break;
        case TA_BIGINT: {
            bool negative = value->kind == TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE;
            if ((!negative && value->kind != TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE) ||
                (value->bytes.length != 0 && value->bytes.data[0] == 0)) return TA_TINYSCRIPT_INVALID;
            ta_bigint *v = ta_bigint_decode(&state->managed, value->bytes,
                negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE);
            return ta_managed_store(state, v) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->status;
        }
        case TA_STRING: {
            ta_bytes bytes = value->bytes;
            if (value->kind != TA_TINYSCRIPT_STRING_VALUE || (bytes.length & 1u) != 0) return TA_TINYSCRIPT_INVALID;
            if (bytes.length / 2 > INT32_MAX) return TA_TINYSCRIPT_LIMIT;
            if (bytes.length <= 2) {
                scalar = INT32_MIN;
                if (bytes.length == 2) scalar += 1u + bytes.data[0] + ((uint32_t)bytes.data[1] << 8);
                break;
            }
            ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
            uint8_t *copy = ta_allocate(&state->managed, bytes.length, 1);
            if (storage == NULL || copy == NULL) return TA_TINYSCRIPT_LIMIT;
            ta_copy(copy, bytes.data, bytes.length);
            *storage = (ta_buffer){copy, bytes.length, bytes.length};
            ta_object obj = {.kind = TA_OBJECT_STRING, .value.string = {storage, bytes.length}};
            return ta_store_object(state, obj) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->status;
        }
        default: return TA_TINYSCRIPT_INVALID;
    }
    return ta_push(state, scalar) ? TA_TINYSCRIPT_OK : (ta_tinyscript_status)state->status;
}

static ta_binary64 ta_pack_value(uint8_t kind, double scalar)
{
    if (kind == TA_NUMBER)
        return (ta_binary64){.number = scalar == scalar ? scalar : ta_binary64_nan()};
    return (ta_binary64){.bits = ta_tag_prefix(kind) | (uint32_t)(int32_t)scalar};
}

static double ta_unpack_scalar(ta_binary64 word)
{
    if (ta_tag_kind(word.bits) == TA_NUMBER) return word.number;
    uint32_t bits = (uint32_t)word.bits;
    return bits <= INT32_MAX ? (double)bits : (double)bits - 4294967296.0;
}

static ta_tinyscript_status ta_import_value(ta_tinyscript_invocation *state, uint8_t expected,
                                            const ta_tinyscript_value *value)
{
    if (expected != TA_DYNAMIC) return ta_import_concrete_value(state, expected, value);
    uint8_t kind;
    switch (value->kind) {
        case TA_TINYSCRIPT_NUMBER_VALUE: kind = TA_NUMBER; break;
        case TA_TINYSCRIPT_BOOLEAN_VALUE: kind = TA_BOOLEAN; break;
        case TA_TINYSCRIPT_NULL_VALUE: kind = TA_NULL; break;
        case TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE: case TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE: kind = TA_BIGINT; break;
        case TA_TINYSCRIPT_STRING_VALUE: kind = TA_STRING; break;
        case TA_TINYSCRIPT_UNDEFINED_VALUE:
            return ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
        default: return TA_TINYSCRIPT_INVALID;
    }
    ta_tinyscript_status status = ta_import_concrete_value(state, kind, value);
    if (status == TA_TINYSCRIPT_OK) {
        ta_binary64 *top = &state->values[state->value_count - 1];
        *top = ta_pack_value(kind, top->number);
    }
    return status;
}

/* A terminal call has no resumable stack. Its result and the realm's
 * slots remain observable until the next successful call. */
static bool ta_between_calls(const ta_tinyscript_invocation *realm)
{
    return realm && (realm->status == TA_TINYSCRIPT_OK || realm->status == TA_TINYSCRIPT_DONE ||
                     realm->status == TA_TINYSCRIPT_THROWN || realm->status == TA_TINYSCRIPT_TRAP);
}

ta_tinyscript_status ta_tinyscript_write_slot(ta_tinyscript_invocation *realm, uint32_t slot,
                                              const ta_tinyscript_value *value)
{
    if (!ta_between_calls(realm) || slot >= realm->slot_count) return TA_TINYSCRIPT_INVALID;
    if (!value) {
        realm->slots[slot].bits = ta_tag_prefix(TA_VOID);
        return TA_TINYSCRIPT_OK;
    }
    /* A primitive import allocates at most one handle, as its final step.
     * Reserve a stack lane up front, so failure cannot consume a handle. */
    size_t used = realm->managed.used;
    uint32_t previous = realm->status;
    realm->value_count = 0;
    ta_tinyscript_status status = ta_import_value(realm, TA_DYNAMIC, value);
    if (status == TA_TINYSCRIPT_OK) realm->slots[slot] = realm->values[0];
    else realm->managed.used = used;
    realm->value_count = 0;
    realm->status = previous;
    return status;
}

ta_tinyscript_status ta_tinyscript_call(ta_tinyscript_invocation *realm, const ta_tinyscript_call_request *request)
{
    if (!ta_between_calls(realm) || !request || (request->argument_count && !request->slots))
        return TA_TINYSCRIPT_INVALID;
    if (!realm->module->explicit_abi) return TA_TINYSCRIPT_UNSUPPORTED;
    if (realm->initializing) return (ta_tinyscript_status)realm->status;
    const ta_prepared_function *function = ta_find_export(realm->module, request->name);
    if (!function || function->type->count != request->argument_count) return TA_TINYSCRIPT_INVALID;
    for (uint32_t i = 0; i < request->argument_count; ++i) {
        if (request->slots[i] >= realm->slot_count) return TA_TINYSCRIPT_INVALID;
        uint8_t expected = function->source_signature ? function->source_signature[i + 1] : function->type->arguments[i];
        if (expected == TA_F32) expected = TA_NUMBER;
        if (expected == TA_ITER_RESULT) expected = TA_RECORD;
        if (expected != TA_DYNAMIC && ta_tag_kind(realm->slots[request->slots[i]].bits) != expected)
            return TA_TINYSCRIPT_INVALID;
    }
    /* All arguments have been checked. Starting the frame cannot allocate. */
    realm->frame_count = 0;
    realm->value_count = request->argument_count;
    for (uint32_t i = 0; i < request->argument_count; ++i) {
        ta_binary64 value = realm->slots[request->slots[i]];
        uint8_t lane = function->type->arguments[i];
        if (lane == TA_F32) realm->values[i].bits = ta_demote_f64(value.number);
        else realm->values[i] = lane == TA_I64 ? value : (ta_binary64){.number = ta_unpack_scalar(value)};
    }
    realm->result_type = function->source_signature ? function->source_signature[0] : function->type->result;
    realm->result_bits = 0;
    realm->effect = (ta_tinyscript_outcome){0};
    realm->input = ta_text("undefined");
    realm->cli_arguments = (ta_wire_join){0};
    realm->resume_kind = TA_TINYSCRIPT_NEXT;
    realm->status = TA_TINYSCRIPT_YIELD;
    return ta_enter_export(realm, function) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
}

static bool ta_bigint_constant(ta_tinyscript_invocation *invocation)
{
    double count = ta_pop(invocation);
    double offset = ta_pop(invocation);
    ta_bytes data = invocation->module->data;
    if (offset < 0 || count < 0 || offset > (double)data.length || count > (double)data.length - offset)
        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    ta_bytes literal = {offset == 0 ? data.data : data.data + (size_t)offset, (size_t)count};
    return ta_managed_store(invocation, ta_bigint_decode(&invocation->managed, literal, TA_BIGINT_MAGNITUDE));
}

static bool ta_bigint_instruction(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_BIGINT_LITERAL) return ta_bigint_constant(invocation);
    const ta_bigint *right = ta_bigint_at(invocation, ta_pop(invocation));
    if (right == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_BIGINT_NONZERO) return ta_push(invocation, right->count != 0);
    if (intrinsic == TA_INTRINSIC_BIGINT_NEGATE)
        return ta_managed_store(invocation, ta_bigint_negate(&invocation->managed, right));
    /* Resolve both handles before allocating. Values are immutable. */
    double left_handle = ta_pop(invocation);
    const ta_bigint *left = ta_bigint_at(invocation, left_handle);
    if (left == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_BIGINT_COMPARE) return ta_push(invocation, ta_bigint_compare(left, right));
    if (intrinsic == TA_INTRINSIC_BIGINT_POWER) {
        if (right->negative) return ta_language_error(invocation, TA_ERROR_RANGEERROR, "BigInt exponent must be nonnegative");
        const ta_bigint *result = ta_bigint_power(&invocation->managed, left, right);
        return result == left ? ta_push(invocation, left_handle) : ta_managed_store(invocation, result);
    }
    ta_bigint_operator operator;
    switch (intrinsic) {
        case TA_INTRINSIC_BIGINT_ADD: operator = TA_BIGINT_ADD; break;
        case TA_INTRINSIC_BIGINT_SUBTRACT: operator = TA_BIGINT_SUBTRACT; break;
        case TA_INTRINSIC_BIGINT_MULTIPLY: operator = TA_BIGINT_MULTIPLY; break;
        default:
            if (right->count == 0) return ta_language_error(invocation, TA_ERROR_RANGEERROR, "BigInt division by zero");
            operator = intrinsic == TA_INTRINSIC_BIGINT_DIVIDE ? TA_BIGINT_DIVIDE : TA_BIGINT_REMAINDER;
            break;
    }
    return ta_managed_store(invocation, ta_bigint_calculate(&invocation->managed,
        (ta_bigint_operation){left, right, operator}));
}

typedef struct {
    ta_bytes units;
    ta_buffer *storage;
    uint8_t single[4];
} ta_string_view;

/* Nonnegative string references address literal records in the image. Negative
 * references encode one code point or address an invocation-owned prefix. */
static bool ta_string_view_at(const ta_tinyscript_invocation *invocation, double reference, ta_string_view *view)
{
    if (reference <= (double)INT32_MIN + 0x110000) {
        uint32_t encoded = (uint32_t)(reference - (double)INT32_MIN);
        uint32_t unit = encoded == 0 ? 0 : encoded - 1;
        size_t length = encoded == 0 ? 0u : 2u;
        if (unit >= 0x10000) {
            uint32_t offset = unit - 0x10000;
            uint32_t low = 0xdc00 + (offset & 1023);
            view->single[2] = (uint8_t)low;
            view->single[3] = (uint8_t)(low >> 8);
            unit = 0xd800 + (offset >> 10);
            length = 4;
        }
        view->single[0] = (uint8_t)unit;
        view->single[1] = (uint8_t)(unit >> 8);
        view->units = (ta_bytes){view->single, length};
        view->storage = NULL;
        return true;
    }
    if (reference >= (double)TA_NAME_REFERENCE && reference < (double)(TA_NAME_REFERENCE + TA_NAME_COUNT)) {
        *view = (ta_string_view){.units = ta_type_name_units((unsigned)(reference - (double)TA_NAME_REFERENCE))};
        return true;
    }
    if (reference > (double)TA_ERROR_NAME_REFERENCE && reference < (double)(TA_ERROR_NAME_REFERENCE + TA_ERROR_COUNT)) {
        unsigned i = (unsigned)(reference - (double)TA_ERROR_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_error_names[i].units, ta_error_names[i].length}};
        return true;
    }
    if (reference >= (double)TA_MATH_NAME_REFERENCE &&
        reference < (double)TA_MATH_NAME_REFERENCE + (int32_t)(sizeof ta_math_constants / sizeof ta_math_constants[0])) {
        unsigned i = (unsigned)(reference - (double)TA_MATH_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_math_constants[i].units, ta_math_constants[i].length}};
        return true;
    }
    if (reference >= (double)TA_FIELD_LENGTH && reference < (double)TA_ERROR_NAME_REFERENCE) {
        unsigned i = (unsigned)(reference - (double)TA_FIELD_LENGTH);
        *view = (ta_string_view){.units = {ta_field_names[i].units, ta_field_names[i].length}};
        return true;
    }
    if (reference == (double)TA_PROTO_NAME_REFERENCE) {
        *view = (ta_string_view){.units = {ta_proto_name, sizeof ta_proto_name}};
        return true;
    }
    if (reference > (double)TA_NATIVE_NAME_REFERENCE && reference < (double)(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_NATIVE_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_native_methods[id].units, ta_native_methods[id].length}};
        return true;
    }
    if (reference > (double)TA_SYMBOL_MEMBER_REFERENCE && reference < (double)(TA_SYMBOL_MEMBER_REFERENCE + TA_SYMBOL_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_SYMBOL_MEMBER_REFERENCE);
        size_t prefix = 2 * (sizeof "Symbol." - 1);
        *view = (ta_string_view){.units = {ta_well_known_symbols[id].units + prefix, ta_well_known_symbols[id].length - prefix}};
        return true;
    }
    if (reference > (double)TA_SYMBOL_NAME_REFERENCE && reference < (double)(TA_SYMBOL_NAME_REFERENCE + TA_SYMBOL_COUNT)) {
        unsigned id = (unsigned)(reference - (double)TA_SYMBOL_NAME_REFERENCE);
        *view = (ta_string_view){.units = {ta_well_known_symbols[id].units, ta_well_known_symbols[id].length}};
        return true;
    }
    if (reference < 0) {
        const ta_object *object = ta_object_at(invocation, -reference, TA_OBJECT_STRING);
        if (!object) return false;
        ta_string_prefix prefix = object->value.string;
        *view = (ta_string_view){.units = {prefix.storage->data, prefix.length}, .storage = prefix.storage};
        return true;
    }
    *view = (ta_string_view){0};
    return reference <= INT32_MAX && ta_literal_utf16_at(invocation->module->data, (uint32_t)reference, &view->units);
}

static bool ta_convert_bigint(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    double input = ta_pop(state);
    if (intrinsic == TA_INTRINSIC_BIGINT_TO_NUMBER) {
        const ta_bigint *integer = ta_bigint_at(state, input);
        if (integer == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ta_bigint_to_number(integer));
    }
    ta_bigint *integer;
    ta_tinyscript_status status;
    if (intrinsic == TA_INTRINSIC_BIGINT_FROM_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, input, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        status = ta_bigint_from_string(&state->managed, text.units, &integer);
    } else status = ta_bigint_from_number(&state->managed, input, &integer);
    if (status == TA_TINYSCRIPT_TRAP)
        return intrinsic == TA_INTRINSIC_BIGINT_FROM_STRING ?
            ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid BigInt string") :
            ta_language_error(state, TA_ERROR_RANGEERROR, "BigInt requires an integral finite number");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    return ta_managed_store(state, integer);
}

static ta_ordered_table *ta_table_at(const ta_tinyscript_invocation *state, double ref, uint8_t type)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_TABLE);
    if (!slot) return NULL;
    ta_ordered_table *table = slot->value.table;
    return table->weak == ta_weak_collection_type(type) &&
        table->mapped == (type == TA_MAP || type == TA_WEAK_MAP) ? table : NULL;
}

static const ta_object *ta_iterator_object(const ta_tinyscript_invocation *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_ITERATOR);
}

static ta_record *ta_record_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_RECORD);
    return slot ? slot->value.ordinary.record : NULL;
}

static bool ta_same_property(const ta_key *left, const ta_key *right)
{
    return left->type == right->type && left->bits == right->bits &&
        left->tail.length == right->tail.length && (left->tail.data == right->tail.data || ta_equal(left->tail, right->tail));
}

static uint32_t ta_shape_find(const ta_record_shape *shape, const ta_key *key)
{
    for (uint32_t i = 0; i < shape->count; ++i)
        if (ta_same_property(&shape->keys[i], key)) return i;
    return shape->count;
}

static uint32_t ta_layout_bucket(uint32_t parent, uint32_t name)
{
    return (parent * 13 + name / 2) % TA_LAYOUT_BUCKETS;
}

/* Index transitions weakly. A live child owns its parent layout; the index
 * itself never keeps a descriptor or any of its instances alive. */
static const ta_record_shape *ta_extend_shape(ta_tinyscript_invocation *state, const ta_record_shape *parent,
                                              const ta_key *key)
{
    uint32_t prefix = parent ? parent->identity : 0;
    uint32_t position = parent ? parent->count : 0;
    uint32_t name = (uint32_t)(int32_t)key->value;
    uint32_t bucket = ta_layout_bucket(prefix, name);
    for (uint32_t id = state->layout_buckets[bucket]; id;) {
        const ta_record_shape *existing = state->objects[-(ptrdiff_t)id].value.shape;
        if (existing->parent == prefix && existing->keys[position].value == key->value) return existing;
        id = existing->bucket_next;
    }
    size_t bytes = sizeof(ta_record_shape) + (position + 1) * sizeof(ta_key);
    ta_record_shape *shape = ta_allocate(&state->managed, bytes, _Alignof(ta_record_shape));
    if (!shape || !ta_store_object(state, (ta_object){.kind = TA_OBJECT_LAYOUT, .value.shape = shape})) return NULL;
    shape->identity = (uint32_t)ta_pop(state);
    shape->count = position + 1;
    shape->parent = prefix;
    if (parent) ta_copy(shape->keys, parent->keys, position * sizeof *shape->keys);
    shape->keys[position] = *key;
    shape->bucket_next = state->layout_buckets[bucket];
    state->layout_buckets[bucket] = shape->identity;
    state->has_layouts = true;
    return shape;
}

static bool ta_text_index(ta_bytes units, const ta_key *key)
{
    return key->type == TA_NUMBER && key->value >= 0 && key->value < (double)(units.length / 2) &&
        (double)(size_t)key->value == key->value;
}

static ta_binary64 ta_unit_value(ta_bytes units, size_t index)
{
    const uint8_t *unit = units.data + 2 * index;
    return ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + unit[0] + (uint32_t)unit[1] * 256);
}

static const ta_key *ta_own_key(const ta_record *record, const ta_key *key)
{
    if (record->string_indices && ta_text_index(((const ta_string_box *)record)->units, key)) {
        static const ta_key attributes = {.type = TA_NUMBER, .read_only = true, .permanent = true};
        return &attributes;
    }
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        uint32_t i = ta_shape_find(shape, key);
        return i < shape->count ? shape->keys + i : NULL;
    }
    if (record->field_count == TA_RECORD_TABLE) return ta_stored_key(&record->properties, key);
    for (uint32_t i = 0; i < record->field_count; ++i)
        if (ta_same_property(&record->fields[i].key, key)) return &record->fields[i].key;
    return NULL;
}

static bool ta_record_own(const ta_record *r, const ta_key *key, uint64_t *value)
{
    if (r->string_indices) {
        ta_bytes units = ((const ta_string_box *)r)->units;
        if (ta_text_index(units, key)) {
            *value = ta_unit_value(units, (size_t)key->value).bits;
            return true;
        }
    }
    if (r->field_count == TA_RECORD_SHAPED) {
        uint32_t i = ta_shape_find(r->compact.shape, key);
        if (i == r->compact.shape->count) return false;
        *value = ta_field_value(r, i);
        return true;
    }
    if (r->field_count == TA_RECORD_TABLE) return ta_map_get(&r->properties, key, value);
    for (uint32_t i = 0; i < r->field_count; ++i) {
        if (!ta_same_property(&r->fields[i].key, key)) continue;
        *value = r->fields[i].value;
        return true;
    }
    return false;
}

static bool ta_record_store(ta_record *r, const ta_map_pair *pair, ta_arena *arena, bool define)
{
    if (r->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = r->compact.shape;
        uint32_t i = ta_shape_find(shape, &pair->key);
        if (i < shape->count && (!define || (!pair->key.hidden && !pair->key.read_only && !pair->key.permanent && ta_tag_kind(pair->value) != TA_ACCESSOR))) {
            *ta_field_address(r, i) = pair->value;
            return true;
        }
        ta_ordered_table table = {.mapped = true};
        for (i = 0; i < shape->count; ++i) {
            ta_map_pair previous = {.key = shape->keys[i], .value = ta_field_value(r, i)};
            if (!ta_map_put(&table, &previous, arena)) return false;
        }
        if (!ta_map_define(&table, pair, arena)) return false;
        r->properties = table;
        r->field_count = TA_RECORD_TABLE;
        return true;
    }
    if (r->field_count == TA_RECORD_TABLE)
        return define ? ta_map_define(&r->properties, pair, arena) : ta_map_put(&r->properties, pair, arena);
    for (uint32_t i = 0; i < r->field_count; ++i) {
        if (!ta_same_property(&r->fields[i].key, &pair->key)) continue;
        if (define) r->fields[i].key = pair->key;
        r->fields[i].value = pair->value;
        return true;
    }
    if (r->field_count < TA_INLINE_FIELDS) {
        r->fields[r->field_count++] = *pair;
        return true;
    }
    ta_ordered_table table = {.mapped = true};
    for (uint32_t i = 0; i < TA_INLINE_FIELDS; ++i)
        if (!ta_map_put(&table, &r->fields[i], arena)) return false;
    if (!ta_map_put(&table, pair, arena)) return false;
    r->properties = table;
    r->field_count = TA_RECORD_TABLE;
    return true;
}

static bool ta_record_put(ta_record *r, const ta_map_pair *pair, ta_arena *arena)
{
    return ta_record_store(r, pair, arena, false);
}

static bool ta_image_field(const ta_key *key)
{
    return key->type == TA_STRING && key->value >= 0 && !key->hidden && !key->host_owned &&
        !key->immutable_binding && !key->read_only && !key->permanent;
}

/* Inline records already have room for two properties. Learn a shared
 * layout at the point where a third key would require a hash table. */
static bool ta_put_data_field(ta_tinyscript_invocation *state, ta_record *record, const ta_map_pair *pair)
{
    if (record->nonextensible && !ta_own_key(record, &pair->key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a property to a non-extensible object");
    const ta_record_shape *shape = NULL;
    if (ta_image_field(&pair->key) && !state->importing_data) {
        if (record->field_count == TA_RECORD_SHAPED) {
            shape = record->compact.shape;
            uint32_t i = ta_shape_find(shape, &pair->key);
            if (i < shape->count) { *ta_field_address(record, i) = pair->value; return true; }
        } else if (record->field_count == TA_INLINE_FIELDS &&
                   ta_image_field(&record->fields[0].key) && ta_image_field(&record->fields[1].key) &&
                   !ta_own_key(record, &pair->key)) {
            shape = ta_extend_shape(state, NULL, &record->fields[0].key);
            if (shape) shape = ta_extend_shape(state, shape, &record->fields[1].key);
            if (!shape) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    if (shape && shape->count < TA_SHAPE_FIELDS) {
        const ta_record_shape *next = ta_extend_shape(state, shape, &pair->key);
        if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (record->field_count == TA_INLINE_FIELDS) {
            uint64_t first = record->fields[0].value, second = record->fields[1].value;
            record->compact.values[0] = first;
            record->compact.values[1] = second;
        }
        if (shape->count >= TA_SHAPE_INLINE) {
            uint32_t capacity = ta_overflow_capacity(shape->count);
            if (shape->count == TA_SHAPE_INLINE + capacity) {
                uint32_t next_capacity = ta_overflow_capacity(next->count);
                uint64_t *values = ta_allocate(&state->managed, next_capacity * sizeof *values, _Alignof(uint64_t));
                if (!values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                if (capacity) ta_copy(values, record->compact.overflow, capacity * sizeof *values);
                record->compact.overflow = values;
            }
        }
        *ta_field_address(record, shape->count) = pair->value;
        record->compact.shape = next;
        record->field_count = TA_RECORD_SHAPED;
        return true;
    }
    return ta_record_put(record, pair, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static ta_array *ta_array_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_ARRAY);
    return slot ? slot->value.array : NULL;
}

static ta_key ta_index_key(double index)
{
    if (index == 0) index = 0;
    else if (index != index) index = ta_binary64_nan();
    return (ta_key){.type = TA_NUMBER, .value = index, .bits = (ta_binary64){.number = index}.bits};
}

static ta_key ta_fixed_key(int32_t);
static unsigned ta_member_function(const ta_tinyscript_invocation *, uint8_t, const ta_key *);

typedef struct { uint8_t owner; const ta_key *key; } ta_property_reference;
static bool ta_inherited_method(const ta_tinyscript_invocation *, ta_property_reference, ta_binary64 *);

static ta_binary64 ta_record_ref(const ta_record *record)
{
    return record ? ta_pack_value(TA_RECORD, record->identity) : ta_pack_value(TA_NULL, 0);
}

static bool ta_callable(ta_binary64 v)
{
    uint8_t kind = ta_tag_kind(v.bits);
    return kind == TA_FUNCTION || kind == TA_NATIVE;
}

static ta_binary64 ta_function_proto_ref(void)
{
    return ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_PROTOTYPE);
}

static ta_record *ta_cached_function_record(const ta_tinyscript_invocation *, ta_binary64);
static bool ta_function_properties(ta_tinyscript_invocation *, ta_binary64 *);
static bool ta_iterator_properties(ta_tinyscript_invocation *, ta_binary64 *);
static unsigned ta_iterator_family(const ta_iterator *);
static unsigned ta_iterator_alias(uint8_t kind, const ta_key *key);
/* The zero handle denotes an unmaterialized intrinsic prototype during
 * internal walks. Guest-visible results are materialized by ta_parent_of. */
static ta_binary64 ta_parent_ref(const ta_tinyscript_invocation *state, ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    uint32_t ref = (uint32_t)object.bits;
    if (ta_callable(object)) {
        const ta_record *record = ta_cached_function_record(state, object);
        if (record) return record->prototype;
        if (kind == TA_NATIVE && ref < TA_NATIVE_COUNT && ta_constructors[ta_constructor_slots[ref]].error > TA_ERROR_ERROR)
            return ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ERROR);
        if (object.bits != ta_function_proto_ref().bits) return ta_function_proto_ref();
    }
    if (kind == TA_ITERATOR) {
        const ta_iterator *it = ta_iterator_object(state, ref)->value.iterator;
        if (it->properties) return ta_record_at(state, it->properties)->prototype;
        uint32_t parent = state->iterator_species[ta_iterator_family(it)];
        if (parent) return ta_pack_value(TA_RECORD, parent);
        if (state->iterator_base) return ta_pack_value(TA_RECORD, state->iterator_base);
    }
    if (kind == TA_RECORD) return ref ? ta_record_at(state, ref)->prototype : ta_pack_value(TA_NULL, 0);
    if (kind == TA_ARRAY && ref) {
        const ta_array *array = ta_array_at(state, ref);
        if (array->prototype.bits) return array->prototype;
        return ta_pack_value(TA_ARRAY, state->array_prototype);
    }
    return ta_pack_value(TA_RECORD, state->root ? state->root->identity : 0);
}

static bool ta_array_own(const ta_array *array, const ta_key *key, uint64_t *value)
{
    if (ta_map_get(&array->elements, key, value)) return true;
    ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
    if (key->type == TA_STRING && ta_same_property(key, &length)) {
        *value = ta_pack_value(TA_NUMBER, array->length).bits;
        return true;
    }
    return false;
}

static bool ta_chain_lookup(const ta_tinyscript_invocation *state, ta_binary64 object,
                            const ta_key *key, uint64_t *value, ta_binary64 *holder)
{
    for (; ta_tag_kind(object.bits) != TA_NULL; object = ta_parent_ref(state, object)) {
        bool found = false;
        uint32_t id = (uint32_t)object.bits;
        if (ta_tag_kind(object.bits) == TA_ARRAY) {
            if (id) found = ta_array_own(ta_array_at(state, id), key, value);
            else {
                ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
                unsigned native = key->type == TA_SYMBOL && (int32_t)key->bits == TA_WELL_KNOWN_ITERATOR ? TA_NATIVE_ARRAY_VALUES :
                    ta_same_property(key, &constructor) ? TA_NATIVE_GLOBAL_ARRAY : ta_member_function(state, TA_ARRAY, key);
                if (native) { *value = ta_pack_value(TA_NATIVE, native).bits; found = true; }
            }
        } else if (ta_tag_kind(object.bits) == TA_ITERATOR) {
            const ta_iterator *it = ta_iterator_object(state, id)->value.iterator;
            found = it->properties && ta_record_own(ta_record_at(state, it->properties), key, value);
        } else if (ta_callable(object)) {
            const ta_record *storage = ta_cached_function_record(state, object);
            found = storage && ta_record_own(storage, key, value);
        } else if (id) found = ta_record_own(ta_record_at(state, id), key, value);
        else if (key->type == TA_STRING && ta_equal(key->tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name})) {
            *value = ta_tag_prefix(0);
            found = true;
        } else {
            ta_binary64 word;
            found = ta_inherited_method(state, (ta_property_reference){TA_RECORD, key}, &word);
            if (found) *value = word.bits;
        }
        if (found) { if (holder) *holder = object; return true; }
    }
    return false;
}

static bool ta_record_lookup(const ta_tinyscript_invocation *state, const ta_record *record, const ta_key *key, uint64_t *value)
{
    return record && (ta_record_own(record, key, value) || ta_chain_lookup(state, record->prototype, key, value, NULL));
}

static bool ta_array_lookup(const ta_tinyscript_invocation *state, const ta_array *array, const ta_key *key, uint64_t *value)
{
    if (ta_array_own(array, key, value)) return true;
    ta_binary64 parent = array->prototype.bits ? array->prototype : ta_pack_value(TA_ARRAY, state->array_prototype);
    return ta_chain_lookup(state, parent, key, value, NULL);
}

static uint64_t ta_array_element(const ta_tinyscript_invocation *state, const ta_array *array, double index)
{
    /* Consecutive own indices occupy the value vector directly. Only a
     * missing own element needs a property key and prototype traversal. */
    if (array->elements.dense && index >= 0 && index < array->elements.size &&
        (uint32_t)index == index) return array->elements.values[(uint32_t)index];
    uint64_t word = ta_tag_prefix(TA_VOID);
    ta_key key = ta_index_key(index);
    ta_array_lookup(state, array, &key, &word);
    return word;
}

static bool ta_array_index(const ta_key *key)
{
    return key->type == TA_NUMBER && key->value >= 0 && key->value < UINT32_MAX &&
        (uint32_t)key->value == key->value;
}

static bool ta_array_put(ta_tinyscript_invocation *state, ta_array *array, const ta_map_pair *pair)
{
    if (array->length_read_only && ta_array_index(&pair->key) && pair->key.value >= array->length)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot extend an array with read-only length");
    if (array->nonextensible && !ta_set_has(&array->elements, &pair->key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot add a property to a non-extensible array");
    if (!array->elements.dense) {
        const ta_key *stored = ta_stored_key(&array->elements, &pair->key);
        if (stored && stored->read_only)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only array property");
    }
    return ta_map_put(&array->elements, pair, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* ArraySetLength deletes from the highest index down. The highest permanent
 * index determines the final length when a shrink can only partly succeed. */
static bool ta_array_resize(ta_array *array, uint32_t requested)
{
    uint32_t length = requested;
    ta_ordered_table *elements = &array->elements;
    if (length < array->length) {
        if (elements->dense) {
            if (elements->size > length) elements->used = elements->size = length;
        } else {
            for (uint32_t i = 0; i < elements->used; ++i) {
                const ta_key *key = &elements->entries[i].key;
                if (key->permanent && ta_array_index(key) && key->value >= length)
                    length = (uint32_t)key->value + 1;
            }
            for (uint32_t i = 0; i < elements->used; ++i) {
                const ta_key *key = &elements->entries[i].key;
                if (ta_array_index(key) && key->value >= length) ta_set_delete(elements, key);
            }
        }
    }
    array->length = length;
    return length == requested;
}

static bool ta_array_length_number(double value)
{
    return value >= 0 && value <= UINT32_MAX && (uint32_t)value == value;
}

static bool ta_array_set_length(ta_tinyscript_invocation *state, ta_array *array, double value)
{
    if (array->length_read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
    if (!ta_array_length_number(value)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (!ta_array_resize(array, (uint32_t)value))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a permanent array element");
    return ta_push(state, value);
}

/* A bounded lookahead lets a numeric fold consume dense elements directly.
 * A hole or a different value type leaves the cursor for the JS callback. */
static bool ta_array_number_span(ta_tinyscript_invocation *state)
{
    ta_binary64 reverse = state->values[--state->value_count];
    ta_binary64 index = state->values[--state->value_count], list = state->values[--state->value_count];
    const ta_array *array = ta_tag_kind(list.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(list)) : NULL;
    if (!array || ta_tag_kind(index.bits) != TA_NUMBER || ta_tag_kind(reverse.bits) != TA_BOOLEAN)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!array->elements.dense || !(index.number >= 0 && index.number < array->elements.size)) return ta_push(state, 0);
    uint32_t first = (uint32_t)index.number;
    if (first != index.number) return ta_push(state, 0);
    bool backward = ta_unpack_scalar(reverse) != 0;
    uint32_t limit = backward ? first + 1 : array->elements.size - first;
    if (limit > 64) limit = 64;
    uint32_t n = 0;
    while (n < limit && ta_tag_kind(array->elements.values[backward ? first - n : first + n]) == TA_NUMBER) ++n;
    return ta_push(state, n);
}

static bool ta_readonly_property(const ta_tinyscript_invocation *, ta_binary64, const ta_key *);

static bool ta_array_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ARRAY_NEW) {
        ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
        if (array == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *array = (ta_array){.elements = {.mapped = true, .dense = true}};
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_IS_ARRAY) {
        ta_binary64 value = state->values[--state->value_count];
        if (ta_tag_kind(value.bits) != TA_ARRAY) return ta_push(state, 0);
        return ta_array_at(state, ta_unpack_scalar(value)) ? ta_push(state, 1) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_UNPACK) {
        ta_binary64 tagged = state->values[--state->value_count];
        double ref = ta_unpack_scalar(tagged);
        if (ta_tag_kind(tagged.bits) != TA_ARRAY || !ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push(state, ref);
    }
    ta_map_pair pair = {0};
    double index = 0;
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SINGLE) pair.value = state->values[--state->value_count].bits;
    if (intrinsic == TA_INTRINSIC_ARRAY_READ || intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) index = ta_pop(state);
    double ref = ta_pop(state);
    ta_array *array = ta_array_at(state, ref);
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_POP) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        if (array->length) {
            ta_key key = ta_index_key(array->length - 1);
            ta_array_lookup(state, array, &key, &value);
            const ta_key *attributes = ta_stored_key(&array->elements, &key);
            if (attributes && attributes->permanent)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a permanent array element");
            if (ta_map_delete(&array->elements, &key, &state->managed) < 0)
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        if (array->length_read_only) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
        if (array->length) --array->length;
        return ta_push_slot(state, (ta_binary64){.bits = value});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_SINGLE) {
        if (ta_tag_kind(pair.value) == TA_NUMBER) {
            double length = (ta_binary64){.bits = pair.value}.number;
            if (!ta_array_set_length(state, array, length)) return false;
            --state->value_count;
            return ta_push(state, ref);
        }
        intrinsic = TA_INTRINSIC_ARRAY_APPEND;
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_LENGTH) return ta_push(state, array->length);
    if (intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH) return ta_array_set_length(state, array, index);
    if (intrinsic == TA_INTRINSIC_ARRAY_HAS) {
        ta_key key = ta_index_key(ta_pop(state));
        return ta_push(state, ta_array_lookup(state, array, &key, &(uint64_t){0}));
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_WRITE) {
        pair.key = ta_index_key(index);
        if (state->has_read_only_fields && !ta_set_has(&array->elements, &pair.key) &&
            ta_readonly_property(state, ta_pack_value(TA_ARRAY, ref), &pair.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only array property");
        if (!ta_array_put(state, array, &pair)) return false;
        if (index >= array->length && index < UINT32_MAX && (uint32_t)index == index)
            array->length = (uint32_t)index + 1;
        return ta_push_slot(state, (ta_binary64){.bits = pair.value});
    }
    if (intrinsic == TA_INTRINSIC_ARRAY_READ)
        return ta_push_slot(state, (ta_binary64){.bits = ta_array_element(state, array, index)});
    if (array->length == UINT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_ARRAY_APPEND) {
        pair.key = ta_index_key(array->length);
        if (!ta_array_put(state, array, &pair)) return false;
    }
    ++array->length;
    return ta_push(state, ref);
}

/* Well-known symbols have image-independent identities. Fresh symbols and
 * the global symbol registry belong to this isolated execution agent. */
static bool ta_read_symbol(const ta_tinyscript_invocation *state, double ref, ta_symbol *out)
{
    if (ref <= -1 && ref > -TA_SYMBOL_COUNT && ref == (int32_t)ref) {
        *out = (ta_symbol){.description = ta_pack_value(TA_STRING, (double)TA_SYMBOL_NAME_REFERENCE - ref).bits};
        return true;
    }
    const ta_object *object = ta_object_at(state, ref, TA_OBJECT_SYMBOL);
    if (!object) return false;
    *out = object->value.symbol;
    return true;
}

static bool ta_user_function(const ta_tinyscript_module *module, double reference)
{
    if (!module->table_count || !(reference >= TA_NATIVE_ISPROTOTYPEOF + 1 && reference < module->tables[0].length))
        return false;
    return module->tables[0].slots[(uint32_t)reference] != 0;
}

/* Positive function references name image entries. Negative references name
 * fresh closure objects, including distinct evaluations of the same arrow. */
static ta_closure *ta_closure_at(const ta_tinyscript_invocation *state, double ref)
{
    const ta_object *slot = ta_object_at(state, -ref, TA_OBJECT_CLOSURE);
    return slot ? slot->value.closure : NULL;
}

static const ta_bound_function *ta_bound_at(const ta_tinyscript_invocation *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_FUNCTION || (int32_t)value.bits >= 0) return NULL;
    const ta_object *o = ta_object_at(state, -ta_unpack_scalar(value), TA_OBJECT_BOUND_FUNCTION);
    return o ? o->value.bound : NULL;
}

static uint32_t ta_function_target(const ta_tinyscript_invocation *state, double ref)
{
    if (ref >= 0) return ta_user_function(state->module, ref) ? (uint32_t)ref : 0;
    if (ta_bound_at(state, ta_pack_value(TA_FUNCTION, ref))) return 1; /* Native forwarding table slot. */
    const ta_closure *closure = ta_closure_at(state, ref);
    return closure && closure->count == closure->capacity ? closure->function : 0;
}

static ta_object *ta_cell_at(ta_tinyscript_invocation *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_CELL);
}

static bool ta_closure_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_CELL_NEW)
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CELL,
            .value.cell = state->values[--state->value_count].bits});
    if (intrinsic == TA_INTRINSIC_CELL_READ || intrinsic == TA_INTRINSIC_CELL_WRITE || intrinsic == TA_INTRINSIC_CELL_INIT) {
        uint64_t value = intrinsic != TA_INTRINSIC_CELL_READ ? state->values[--state->value_count].bits : 0;
        ta_object *obj = ta_cell_at(state, ta_pop(state));
        if (!obj) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (obj->value.cell == ta_tag_prefix(0) && intrinsic != TA_INTRINSIC_CELL_INIT)
            return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Binding is uninitialized");
        if (obj->value.cell != ta_tag_prefix(0) && intrinsic == TA_INTRINSIC_CELL_INIT)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (intrinsic == TA_INTRINSIC_CELL_READ) return ta_push_slot(state, (ta_binary64){.bits = obj->value.cell});
        obj->value.cell = value;
        return true;
    }
    uint32_t index = (uint32_t)(int32_t)ta_pop(state);
    if (intrinsic == TA_INTRINSIC_CLOSURE_NEW) {
        double function = ta_pop(state);
        if (!ta_user_function(state->module, function) || index > TA_MAX_LOCALS)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_closure *closure = ta_allocate(&state->managed, sizeof *closure + index * sizeof(uint32_t), _Alignof(ta_closure));
        if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *closure = (ta_closure){.function = (uint32_t)function, .capacity = index};
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_CLOSURE, .value.closure = closure});
    }
    ta_binary64 value = state->values[--state->value_count];
    bool append = intrinsic == TA_INTRINSIC_CLOSURE_CAPTURE;
    if (!append && ta_tag_kind(value.bits) != TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double ref = append ? value.number : ta_unpack_scalar(value);
    ta_closure *closure = ta_closure_at(state, ref);
    if (!closure) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (append) {
        if (closure->count >= closure->capacity || !ta_cell_at(state, index)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        closure->cells[closure->count++] = index;
        return ta_push(state, ref);
    }
    return index < closure->count ? ta_push(state, closure->cells[index]) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

static void ta_string_key_units(ta_key *key, ta_bytes units)
{
    if (units.length > 4) key->tail = units;
    else {
        key->bits = (uint64_t)units.length << 32;
        for (size_t i = 0; i < units.length; ++i) key->bits |= (uint64_t)units.data[i] << (8 * i);
    }
}

static bool ta_make_key(const ta_tinyscript_invocation *state, ta_key *key)
{
    uint8_t type = key->type;
    double value = key->value;
    if (type == TA_NUMBER) {
        if (value == 0) key->value = 0;
        else if (value != value) key->value = ta_binary64_nan();
        key->bits = (ta_binary64){.number = key->value}.bits;
        return true;
    }
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return false;
    switch (type) {
        case TA_BOOLEAN:
            if (value != 0 && value != 1) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_NULL: case TA_VOID: return value == 0;
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(state, value, &view)) return false;
            ta_string_key_units(key, view.units);
            return true;
        }
        case TA_BIGINT: {
            const ta_bigint *integer = ta_bigint_at(state, value);
            if (integer == NULL) return false;
            key->bits = integer->negative;
            key->tail = (ta_bytes){(const uint8_t *)integer->limbs, (size_t)integer->count * sizeof(uint32_t)};
            return true;
        }
        case TA_SYMBOL: {
            ta_symbol symbol;
            if (!ta_read_symbol(state, value, &symbol)) return false;
            key->bits = (uint32_t)(int32_t)value;
            return true;
        }
        case TA_ITERATOR:
            if (!ta_iterator_object(state, value)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_FUNCTION:
            if (!ta_function_target(state, value)) return false;
            key->bits = (uint32_t)(int32_t)value;
            return true;
        case TA_NATIVE:
            if (value <= 0 || value >= (double)TA_NATIVE_COUNT) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_RECORD:
            if (!ta_record_at(state, value)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_WEAK_REF:
            if (!ta_object_at(state, value, TA_OBJECT_WEAK_REF)) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_ARRAY:
            if (ta_array_at(state, value) == NULL) return false;
            key->bits = (uint32_t)value;
            return true;
        case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP:
            if (ta_table_at(state, value, key->type) == NULL) return false;
            key->bits = (uint32_t)value;
            return true;
        default: return false;
    }
}

static bool ta_string_iter_element(ta_tinyscript_invocation *state)
{
    double index = ta_pop(state);
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text) || !(index >= 0 && index < (double)(text.units.length / 2)) ||
        (uint32_t)index != index) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t cursor = (size_t)index * 2;
    return ta_push(state, (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor));
}

static bool ta_iterator_make(ta_tinyscript_invocation *state)
{
    unsigned mode = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 source = state->values[--state->value_count];
    uint8_t kind = ta_tag_kind(source.bits);
    double ref = ta_unpack_scalar(source);
    bool empty = mode == TA_ITER_OPTIONAL && (kind == TA_VOID || kind == TA_NULL);
    if (mode == TA_ITER_OPTIONAL) mode = TA_ITER_DEFAULT;
    if (mode > TA_ITER_ENTRIES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (kind == TA_ITERATOR && mode == TA_ITER_DEFAULT)
        return ta_iterator_object(state, ref) ? ta_push(state, ref) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_collection_type(kind)) {
        ta_ordered_table *table = ta_table_at(state, ref, kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_table_observe(table, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (kind == TA_ARRAY) {
        if (!ta_array_at(state, ref)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (kind == TA_STRING && mode == TA_ITER_DEFAULT) {
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (!empty) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode == TA_ITER_DEFAULT) mode = kind == TA_MAP ? TA_ITER_ENTRIES : TA_ITER_VALUES;
    ta_iterator *iterator = ta_allocate(&state->managed, sizeof *iterator, _Alignof(ta_iterator));
    if (!iterator) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *iterator = (ta_iterator){.receiver = ref, .source = kind, .mode = (uint8_t)mode, .done = empty, .current = ta_tag_prefix(TA_VOID)};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = iterator});
}

static bool ta_iterator_pair(ta_tinyscript_invocation *state, uint64_t key, uint64_t value)
{
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    uint64_t *elements = ta_allocate(&state->managed, 2 * sizeof *elements, _Alignof(uint64_t));
    if (!array || !elements) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    elements[0] = key;
    elements[1] = value;
    *array = (ta_array){.length = 2,
        .elements = {.mapped = true, .dense = true, .size = 2, .used = 2, .capacity = 2, .values = elements}};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

static bool ta_array_like_length(ta_tinyscript_invocation *, ta_binary64, uint64_t *);
static bool ta_array_like_index(ta_tinyscript_invocation *, ta_binary64, uint64_t, uint64_t *);

static unsigned ta_iterator_next_id(const ta_iterator *it)
{
    if (it->array_like) return TA_NATIVE_ARRAY_ITERATOR_NEXT;
    return it->source < sizeof ta_iterator_next_ids ? ta_iterator_next_ids[it->source] : 0;
}

static bool ta_iterator_advance(ta_tinyscript_invocation *state, ta_iterator *it)
{
    if (it->done) return true;
    uint64_t key = 0, value = 0;
    if (it->array_like) {
        uint64_t length;
        if (!ta_array_like_length(state, ta_pack_value(it->source, it->receiver), &length)) return false;
        if (it->index >= length) it->done = true;
        else {
            key = ta_index_key((double)it->index).bits;
            if (it->mode != TA_ITER_KEYS &&
                !ta_array_like_index(state, ta_pack_value(it->source, it->receiver), it->index, &value)) return false;
            ++it->index;
        }
    } else if (it->source == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, it->receiver);
        if (it->index >= array->length) it->done = true;
        else {
            key = (ta_binary64){.number = (double)it->index}.bits;
            if (it->mode != TA_ITER_KEYS) value = ta_array_element(state, array, (double)it->index);
            ++it->index;
        }
    } else if (it->source == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, it->receiver, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        size_t cursor = (size_t)it->index * 2;
        if (cursor >= text.units.length) it->done = true;
        else {
            double character = (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor);
            value = ta_pack_value(TA_STRING, character).bits;
            it->index = (uint32_t)(cursor / 2);
        }
    } else {
        const ta_ordered_table *table = ta_table_at(state, it->receiver, it->source);
        uint32_t slot = ta_table_advance(table, &it->table);
        if (!slot) it->done = true;
        else {
            if (it->mode != TA_ITER_VALUES || it->source == TA_SET) {
                const ta_key *entry = &table->entries[slot - 1].key;
                key = ta_pack_value(entry->type, entry->value).bits;
            }
            if (it->mode != TA_ITER_KEYS) value = it->source == TA_MAP ? table->values[slot - 1] : key;
        }
    }
    if (it->done) it->current = ta_tag_prefix(TA_VOID);
    else if (it->mode == TA_ITER_ENTRIES) {
        if (!ta_iterator_pair(state, key, value)) return false;
        it->current = ta_pack_value(TA_ARRAY, ta_pop(state)).bits;
    } else it->current = it->mode == TA_ITER_KEYS ? key : value;
    return true;
}

static bool ta_value_test(ta_tinyscript_invocation *, uint32_t);
static bool ta_new_record(ta_tinyscript_invocation *, ta_record *, const ta_map_pair *);
static bool ta_ensure_root(ta_tinyscript_invocation *);

static bool ta_iteration_record(ta_tinyscript_invocation *state, const ta_iterator *it)
{
    if (!state->iterator_result_layout) {
        ta_key value = ta_fixed_key(TA_FIELD_VALUE), done = ta_fixed_key(TA_FIELD_DONE);
        const ta_record_shape *shape = ta_extend_shape(state, NULL, &value);
        if (shape) shape = ta_extend_shape(state, shape, &done);
        if (!shape) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->iterator_result_layout = shape->identity;
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *record = ta_record_at(state, state->values[state->value_count - 1].number);
    record->field_count = TA_RECORD_SHAPED;
    record->compact.shape = state->objects[-(ptrdiff_t)state->iterator_result_layout].value.shape;
    record->compact.values[0] = it->current;
    record->compact.values[1] = ta_pack_value(TA_BOOLEAN, it->done).bits;
    record->compact.overflow = NULL;
    return true;
}

static bool ta_iter_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_ITER_MAKE) return ta_iterator_make(state);
    double ref = ta_pop(state);
    if (intrinsic == TA_INTRINSIC_ITER_RESULT_DONE || intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE) {
        /* Old images specialized these reads. The done import returns i32
         * truth, whereas value returns the current tagged property. */
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_key key = ta_fixed_key(intrinsic == TA_INTRINSIC_ITER_RESULT_DONE ? TA_FIELD_DONE : TA_FIELD_VALUE);
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, record, &key, &value.bits);
        if (!ta_push_slot(state, value)) return false;
        return intrinsic == TA_INTRINSIC_ITER_RESULT_VALUE || ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH);
    }
    const ta_object *object = ta_iterator_object(state, ref);
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    if (!ta_iterator_advance(state, it)) return false;
    if (intrinsic == TA_INTRINSIC_ITER_STEP) return ta_push_slot(state, (ta_binary64){.bits = it->done ? ta_tag_prefix(0) : it->current});
    return ta_iteration_record(state, it);
}

static bool ta_can_be_held_weakly(ta_tinyscript_invocation *state, const ta_key *key)
{
    if (ta_object_type(key->type)) return true;
    ta_symbol symbol;
    return key->type == TA_SYMBOL && ta_read_symbol(state, key->value, &symbol) && !symbol.registered;
}

static bool ta_table_consume(ta_tinyscript_invocation *state, ta_ordered_table *table, ta_binary64 element)
{
    ta_map_pair pair = {0};
    if (table->mapped) {
        uint8_t kind = ta_tag_kind(element.bits);
        if (!ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double ref = ta_unpack_scalar(element);
        if (kind == TA_ARRAY) {
            const ta_array *entry = ta_array_at(state, ref);
            if (!entry) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            element.bits = ta_array_element(state, entry, 0);
            pair.value = ta_array_element(state, entry, 1);
        } else if (kind == TA_RECORD) {
            const ta_record *record = ta_record_at(state, ref);
            if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            ta_key zero = ta_index_key(0), one = ta_index_key(1);
            element.bits = pair.value = ta_tag_prefix(TA_VOID);
            ta_record_lookup(state, record, &zero, &element.bits);
            ta_record_lookup(state, record, &one, &pair.value);
        } else {
            ta_key identity = {.type = kind, .value = ref};
            if (!ta_make_key(state, &identity))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            element.bits = pair.value = ta_tag_prefix(TA_VOID);
        }
    }
    pair.key = (ta_key){.type = ta_tag_kind(element.bits), .value = ta_unpack_scalar(element)};
    if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (table->weak && !ta_can_be_held_weakly(state, &pair.key))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
    bool ok = table->mapped ? ta_map_put(table, &pair, &state->managed) : ta_set_add(table, &pair.key, &state->managed);
    return ok || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static void ta_sift_index(uint32_t *indices, uint32_t count, uint32_t root)
{
    uint32_t value = indices[root];
    while (root < count / 2) {
        uint32_t child = root * 2 + 1;
        if (child + 1 < count && indices[child] < indices[child + 1]) ++child;
        if (value >= indices[child]) break;
        indices[root] = indices[child];
        root = child;
    }
    indices[root] = value;
}

static bool ta_array_index_in_span(const ta_key *key, uint32_t first, uint32_t length)
{
    return key->type == TA_NUMBER && key->value >= first && key->value < length &&
           (uint32_t)key->value == key->value;
}

/* Index data can be sparse at every level. Count and collect only inherited
 * indices in the uncovered range so billion-hole arrays stay cheap. */
static size_t ta_inherited_array_indices(const ta_tinyscript_invocation *state, const ta_array *array,
                                         uint32_t first, uint32_t *indices)
{
    size_t count = 0;
    ta_binary64 parent = array->prototype.bits ? array->prototype : ta_pack_value(TA_ARRAY, state->array_prototype);
    for (; ta_tag_kind(parent.bits) != TA_NULL; parent = ta_parent_ref(state, parent)) {
        uint32_t ref = (uint32_t)parent.bits;
        if (!ref) continue; /* Virtual intrinsic prototypes have no indexed properties. */
        const ta_ordered_table *table;
        if (ta_tag_kind(parent.bits) == TA_ARRAY) table = &ta_array_at(state, ref)->elements;
        else {
            const ta_record *record = ta_record_at(state, ref);
            /* Shared shapes contain only named string keys. */
            if (record->field_count == TA_RECORD_SHAPED) continue;
            if (record->field_count != TA_RECORD_TABLE) {
                for (uint32_t i = 0; i < record->field_count; ++i) {
                    const ta_key *key = &record->fields[i].key;
                    if (!ta_array_index_in_span(key, first, array->length)) continue;
                    if (indices) indices[count] = (uint32_t)key->value;
                    ++count;
                }
                continue;
            }
            table = &record->properties;
        }
        for (uint32_t i = 0; i < table->used; ++i) {
            ta_key key = table->dense ? ta_index_key(i) : table->entries[i].key;
            if (!ta_array_index_in_span(&key, first, array->length)) continue;
            if (indices) indices[count] = (uint32_t)key.value;
            ++count;
        }
    }
    return count;
}

/* Array iteration visits numeric positions in ascending order. An entire
 * gap contributes one undefined Set key (or fails as a Map entry). */
static bool ta_array_into_table(ta_tinyscript_invocation *state, ta_ordered_table *table, const ta_array *array)
{
    const ta_ordered_table *elements = &array->elements;
    ta_binary64 hole = {.bits = ta_tag_prefix(TA_VOID)};
    uint32_t first = 0;
    if (elements->dense) {
        for (; first < elements->size; ++first)
            if (!ta_table_consume(state, table, (ta_binary64){.bits = elements->values[first]})) return false;
        if (first == array->length) return true;
    }
    size_t inherited = ta_inherited_array_indices(state, array, first, NULL);
    if (elements->dense && !inherited) return ta_table_consume(state, table, hole);
    size_t own = elements->dense ? 0 : elements->size;
    /* Borrow scratch space at the far end of the invocation arena. */
    ta_arena *arena = &state->managed;
    size_t capacity = arena->capacity;
    if (inherited > UINT32_MAX - own || own + inherited > (capacity - arena->used) / sizeof(uint32_t))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uintptr_t end = (uintptr_t)(arena->data + capacity - (own + inherited) * sizeof(uint32_t));
    end -= end % _Alignof(uint32_t);
    if (end < (uintptr_t)(arena->data + arena->used)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t *indices = (uint32_t *)end;
    arena->capacity = end - (uintptr_t)arena->data;
    uint32_t count = inherited ? (uint32_t)ta_inherited_array_indices(state, array, first, indices) : 0;
    if (!elements->dense) for (uint32_t i = 0; i < elements->used; ++i) {
        const ta_key *key = &elements->entries[i].key;
        if (ta_array_index_in_span(key, first, array->length)) indices[count++] = (uint32_t)key->value;
    }
    for (uint32_t i = count / 2; i > 0; --i) ta_sift_index(indices, count, i - 1);
    for (uint32_t i = count; i > 1; --i) {
        uint32_t top = indices[0];
        indices[0] = indices[i - 1];
        indices[i - 1] = top;
        ta_sift_index(indices, i - 1, 0);
    }
    bool ok = true;
    uint32_t next = first;
    for (uint32_t i = 0; i < count && ok; ++i) {
        uint32_t index = indices[i];
        if (index < next) continue;
        if (next != index) ok = ta_table_consume(state, table, hole);
        if (ok) ok = ta_table_consume(state, table, (ta_binary64){.bits = ta_array_element(state, array, index)});
        next = index + 1;
    }
    if (ok && next < array->length) ok = ta_table_consume(state, table, hole);
    arena->capacity = capacity;
    return ok;
}

static bool ta_construct_table(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_ordered_table *set = ta_allocate(&state->managed, sizeof *set, _Alignof(ta_ordered_table));
    if (set == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    bool map = intrinsic == TA_INTRINSIC_MAP_NEW || intrinsic == TA_INTRINSIC_MAP_FROM_MAP || intrinsic == TA_INTRINSIC_MAP_FROM_ARRAY;
    bool weak = intrinsic == TA_INTRINSIC_WEAK_MAP_NEW || intrinsic == TA_INTRINSIC_WEAK_SET_NEW;
    if (weak) map = intrinsic == TA_INTRINSIC_WEAK_MAP_NEW;
    *set = (ta_ordered_table){.mapped = map, .weak = weak, .dense = !weak};
    if (intrinsic == TA_INTRINSIC_SET_FROM_SET || intrinsic == TA_INTRINSIC_MAP_FROM_MAP) {
        const ta_ordered_table *source = ta_table_at(state, ta_pop(state), map ? TA_MAP : TA_SET);
        if (source == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_set_copy(set, source, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else if (intrinsic == TA_INTRINSIC_SET_FROM_ARRAY || intrinsic == TA_INTRINSIC_MAP_FROM_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_pop(state));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_array_into_table(state, set, array)) return false;
    } else if (intrinsic == TA_INTRINSIC_SET_FROM_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        size_t cursor = 0;
        while (cursor < text.units.length) {
            double element = (double)INT32_MIN + 1 + ta_next_codepoint(text.units, &cursor);
            ta_key key = {.type = TA_STRING, .value = element};
            if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_set_add(set, &key, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_TABLE, .value.table = set});
}

static bool ta_identity_valid(const ta_tinyscript_invocation *state, uint8_t kind, double scalar)
{
    switch (kind) {
        case TA_SYMBOL: return ta_read_symbol(state, scalar, &(ta_symbol){0});
        case TA_ITERATOR: return ta_iterator_object(state, scalar) != NULL;
        case TA_FUNCTION: return ta_function_target(state, scalar) != 0;
        case TA_NATIVE: return scalar >= 1 && scalar < (double)TA_NATIVE_COUNT;
        case TA_RECORD: return ta_record_at(state, scalar) != NULL;
        case TA_WEAK_REF: return ta_object_at(state, scalar, TA_OBJECT_WEAK_REF) != NULL;
        case TA_ARRAY: return ta_array_at(state, scalar) != NULL;
        default: return (ta_collection_type(kind) || ta_weak_collection_type(kind)) && ta_table_at(state, scalar, kind);
    }
}

/* Resolve references in the invocation that owns the tagged word. Forged
 * words from independently produced WASM take the usual trap path. */
static bool ta_value_test(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 right = state->values[--state->value_count];
    bool comparing = intrinsic == TA_INTRINSIC_VALUE_EQUAL;
    ta_binary64 left = comparing ? state->values[--state->value_count] : right;
    uint8_t type = ta_tag_kind(left.bits);
    if (comparing && type != ta_tag_kind(right.bits)) return ta_push(state, 0);
    double a = ta_unpack_scalar(left);
    double b = ta_unpack_scalar(right);
    bool result;
    switch (type) {
        case TA_VOID: case TA_NULL:
            if (a != 0 || b != 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing;
            break;
        case TA_BOOLEAN:
            if ((a != 0 && a != 1) || (b != 0 && b != 1)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? a == b : a != 0;
            break;
        case TA_NUMBER: result = comparing ? a == b : a != 0 && a == a; break;
        case TA_BIGINT: {
            const ta_bigint *x = ta_bigint_at(state, a);
            const ta_bigint *y = comparing ? ta_bigint_at(state, b) : x;
            if (x == NULL || y == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? ta_bigint_compare(x, y) == 0 : x->count != 0;
            break;
        }
        case TA_STRING: {
            ta_string_view x, y;
            if (!ta_string_view_at(state, a, &x) || (comparing && !ta_string_view_at(state, b, &y)))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = comparing ? ta_equal(x.units, y.units) : x.units.length != 0;
            break;
        }
        default:
            if (!ta_identity_valid(state, type, a) || (comparing && !ta_identity_valid(state, type, b)))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            result = !comparing || a == b;
            break;
    }
    return ta_push(state, result);
}

static bool ta_boolean_result(ta_tinyscript_invocation *state)
{
    return ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH) &&
        ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
}

static bool ta_tagged_yield(const ta_tinyscript_invocation *state)
{
    return state->status == TA_TINYSCRIPT_SUSPENDED &&
        (state->pending_intrinsic == TA_INTRINSIC_YIELD_VALUE || state->pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE);
}

static ta_binary64 ta_terminal_value(const ta_tinyscript_invocation *state)
{
    if (!state->effect.has_result) return (ta_binary64){.bits = ta_tag_prefix(TA_VOID)};
    if (state->result_type == TA_DYNAMIC || ta_tagged_yield(state)) return (ta_binary64){.bits = state->result_bits};
    return ta_pack_value(state->result_type == TA_F32 ? TA_NUMBER : state->result_type, state->effect.number);
}

ta_tinyscript_status ta_tinyscript_save_result(ta_tinyscript_invocation *realm, uint32_t slot)
{
    if (!realm || (realm->status != TA_TINYSCRIPT_DONE && realm->status != TA_TINYSCRIPT_THROWN) || slot >= realm->slot_count) return TA_TINYSCRIPT_INVALID;
    if (realm->result_type == TA_I64) return TA_TINYSCRIPT_UNSUPPORTED;
    ta_binary64 value = ta_terminal_value(realm);
    /* Check host-facing results even for hand-authored WASM carrying ABI
     * metadata. Never pin a stale handle that could gain a new identity. */
    uint32_t terminal_status = realm->status;
    if (!ta_push_slot(realm, value) || !ta_value_test(realm, TA_INTRINSIC_VALUE_TRUTH)) {
        realm->value_count = 0;
        realm->status = terminal_status;
        return TA_TINYSCRIPT_TRAP;
    }
    --realm->value_count;
    realm->slots[slot] = value;
    return TA_TINYSCRIPT_OK;
}

typedef struct ta_join_frame {
    struct ta_join_frame *parent;
    const ta_array *array;
    const ta_record *error;
    uint32_t next;
    size_t start, after_name;
} ta_join_frame;

static void ta_write_ascii_units(ta_writer *out, ta_bytes text)
{
    ta_buffer *buffer = out->output;
    if (text.length > (buffer->capacity - buffer->length) / 2) { out->failed = true; return; }
    for (size_t i = 0; i < text.length; ++i) {
        buffer->data[buffer->length++] = text.data[i];
        buffer->data[buffer->length++] = 0;
    }
}

/* A native toString returns three contiguous text fragments. Retain the
 * receiver until the enclosing conversion writes the UTF-16 result once. */


static ta_key ta_protocol_key(int id)
{
    return (ta_key){.type = TA_SYMBOL, .bits = (uint32_t)id, .value = id};
}

static ta_key ta_native_key(unsigned id)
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

static bool ta_is_native_name(const ta_key *key, unsigned id)
{
    ta_key name = ta_native_key(id);
    return ta_same_property(key, &name);
}

static ta_key ta_fixed_key(int32_t reference)
{
    unsigned i = (unsigned)(reference - TA_FIELD_LENGTH);
    return (ta_key){.type = TA_STRING, .value = reference,
        .tail = {ta_field_names[i].units, ta_field_names[i].length}};
}

static ta_key ta_fixed_attributes(int32_t reference, bool writable, bool configurable)
{
    ta_key key = ta_fixed_key(reference);
    key.read_only = !writable;
    key.permanent = !configurable;
    return key;
}

static ta_binary64 ta_error_field(const ta_tinyscript_invocation *state, const ta_record *record, int32_t name, int32_t fallback)
{
    ta_key key = ta_fixed_key(name);
    ta_binary64 field;
    if (ta_record_lookup(state, record, &key, &field.bits) && ta_tag_kind(field.bits) != TA_VOID) return field;
    return ta_pack_value(TA_STRING, fallback);
}

static const ta_binary64 *ta_boxed_primitive(const ta_tinyscript_invocation *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!object || !object->value.ordinary.boxed) return NULL;
    return &((const ta_boxed_record *)object->value.ordinary.record)->primitive;
}

/* Wrapper methods use the private primitive slot. Inheriting from a
 * wrapper prototype grants its methods without granting its brand. */
static bool ta_primitive_receiver(ta_tinyscript_invocation *state, ta_binary64 receiver, uint8_t expected,
                                  ta_binary64 *value)
{
    const ta_binary64 *boxed = ta_boxed_primitive(state, receiver);
    *value = boxed ? *boxed : receiver;
    return ta_tag_kind(value->bits) == expected || ta_language_error(state, TA_ERROR_TYPEERROR,
        expected == TA_NUMBER ? "Number method requires a Number receiver" :
        expected == TA_STRING ? "String method requires a String receiver" :
        expected == TA_SYMBOL ? "Symbol method requires a Symbol receiver" :
        expected == TA_BOOLEAN ? "Boolean method requires a Boolean receiver" : "BigInt method requires a BigInt receiver");
}

static bool ta_record_primitive(ta_tinyscript_invocation *state, const ta_record *record, ta_primitive_hint hint, ta_binary64 *result)
{
    if (!record) return false;
    ta_key special = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, record, &special, &method);
    bool exotic = method != ta_tag_prefix(TA_VOID) && method != ta_tag_prefix(TA_NULL);
    for (unsigned attempt = 0; attempt < (exotic ? 1u : 2u); ++attempt) {
        if (!exotic) {
            unsigned id = ((hint == TA_HINT_STRING) != (attempt != 0)) ? TA_NATIVE_TOSTRING : TA_NATIVE_VALUEOF;
            ta_key name = ta_native_key(id);
            if (!ta_record_lookup(state, record, &name, &method) || ta_tag_kind(method) != TA_NATIVE) continue;
        }
        if (ta_tag_kind(method) != TA_NATIVE) return false;
        switch ((uint32_t)method) {
            case TA_NATIVE_PROTO_SYMBOL_VALUEOF: case TA_NATIVE_PROTO_SYMBOL_TOSTRING: case TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE:
            case TA_NATIVE_PROTO_BOOLEAN_VALUEOF: case TA_NATIVE_PROTO_BOOLEAN_TOSTRING:
            case TA_NATIVE_PROTO_STRING_TOSTRING: case TA_NATIVE_PROTO_STRING_VALUEOF:
            case TA_NATIVE_PROTO_NUMBER_TOSTRING: case TA_NATIVE_PROTO_BIGINT_TOSTRING:
            case TA_NATIVE_PROTO_NUMBER_VALUEOF: case TA_NATIVE_PROTO_BIGINT_VALUEOF: {
                uint32_t id = (uint32_t)method;
                if (!ta_primitive_receiver(state, ta_pack_value(TA_RECORD, record->identity),
                                           ta_native_methods[id].owner, result)) return false;
                if (id == TA_NATIVE_PROTO_SYMBOL_TOSTRING || id == TA_NATIVE_PROTO_BOOLEAN_TOSTRING || id == TA_NATIVE_PROTO_NUMBER_TOSTRING || id == TA_NATIVE_PROTO_BIGINT_TOSTRING)
                    *result = ta_pack_value(TA_BOXED_PRIMITIVE_TEXT, record->identity);
                return true;
            }
            case TA_NATIVE_VALUEOF: break; /* The receiver is still an object. */
            case TA_NATIVE_ERROR_TOSTRING: *result = ta_pack_value(TA_ERROR_TEXT, record->identity); return true;
            case TA_NATIVE_TOSTRING: *result = ta_pack_value(TA_OBJECT_TAG_TEXT, record->identity); return true;
            case TA_NATIVE_ISPROTOTYPEOF: *result = ta_pack_value(TA_BOOLEAN, 0); return true;
            case TA_NATIVE_PROPERTYISENUMERABLE: case TA_NATIVE_HASOWNPROPERTY: {
                static const uint8_t def[] = "d\0e\0f\0a\0u\0l\0t";
                ta_bytes units = exotic && hint == TA_HINT_DEFAULT ? (ta_bytes){def, sizeof def} :
                    ta_type_name_units(!exotic ? TA_NAME_UNDEFINED : hint == TA_HINT_STRING ? TA_NAME_STRING : TA_NAME_NUMBER);
                ta_key key = {.type = TA_STRING, .tail = units};
                const ta_key *stored = ta_own_key(record, &key);
                *result = ta_pack_value(TA_BOOLEAN, stored && ((uint32_t)method != TA_NATIVE_PROPERTYISENUMERABLE || !stored->hidden));
                return true;
            }
            default: return false;
        }
    }
    return false;
}

/* BuiltinBrand and @@toStringTag are distinct. Map, Symbol and iterator
 * prototypes supply their own tag before a change to Object.prototype can
 * be observed; ordinary objects and arrays consult their actual chain. */
static bool ta_write_object_tag(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_writer *writer)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    uint64_t custom = ta_tag_prefix(TA_VOID);
    const char *name;
    switch (kind) {
        case TA_RECORD: {
            const ta_object *object = ta_object_at(state, ref, TA_OBJECT_RECORD);
            if (!object) return false;
            ta_record_lookup(state, object->value.ordinary.record, &key, &custom);
            name = object->value.ordinary.error ? "Error" : object->value.ordinary.regexp ? "RegExp" : "Object";
            if (object->value.ordinary.boxed) {
                uint8_t primitive = ta_tag_kind(((const ta_boxed_record *)object->value.ordinary.record)->primitive.bits);
                if (primitive == TA_BOOLEAN) name = "Boolean";
                if (primitive == TA_NUMBER) name = "Number";
                if (primitive == TA_STRING) name = "String";
            }
            break;
        }
        case TA_ARRAY: {
            const ta_array *array = ta_array_at(state, ref);
            if (!array) return false;
            ta_array_lookup(state, array, &key, &custom);
            name = "Array";
            break;
        }
        case TA_ITERATOR: {
            const ta_object *object = ta_iterator_object(state, ref);
            if (!object) return false;
            const ta_iterator *it = object->value.iterator;
            uint32_t record = it->properties ? it->properties : state->iterator_species[ta_iterator_family(it)];
            if (record) {
                ta_record_lookup(state, ta_record_at(state, record), &key, &custom);
                name = "Object";
            } else {
                name = it->array_like || it->source == TA_ARRAY ? "Array Iterator" : it->source == TA_SET ? "Set Iterator" :
                    it->source == TA_MAP ? "Map Iterator" : "String Iterator";
            }
            break;
        }
        case TA_VOID: name = "Undefined"; break;
        case TA_NULL: name = "Null"; break;
        case TA_BOOLEAN: case TA_NUMBER: case TA_STRING: case TA_BIGINT: case TA_SYMBOL: {
            uint32_t prototype = kind == TA_BOOLEAN ? state->boolean_prototype : kind == TA_NUMBER ? state->number_prototype :
                kind == TA_STRING ? state->string_prototype : kind == TA_BIGINT ? state->bigint_prototype : state->symbol_prototype;
            bool named_by_tag = kind == TA_BIGINT || kind == TA_SYMBOL;
            if (prototype || !named_by_tag)
                ta_record_lookup(state, prototype ? ta_record_at(state, prototype) : state->root, &key, &custom);
            name = kind == TA_BOOLEAN ? "Boolean" : kind == TA_NUMBER ? "Number" : kind == TA_STRING ? "String" :
                prototype ? "Object" : kind == TA_SYMBOL ? "Symbol" : "BigInt";
            break;
        }
        case TA_WEAK_REF: name = "WeakRef"; break;
        case TA_MAP: name = "Map"; break;
        case TA_SET: name = "Set"; break;
        case TA_WEAK_MAP: name = "WeakMap"; break;
        case TA_WEAK_SET: name = "WeakSet"; break;
        default:
            ta_record_lookup(state, state->root, &key, &custom);
            switch (kind) {
                case TA_NATIVE: case TA_FUNCTION: name = "Function"; break;
                default: return false;
            }
    }
    ta_write_ascii_units(writer, ta_text("[object "));
    if (ta_tag_kind(custom) == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = custom}), &text)) return false;
        ta_write(writer, text.units);
    } else ta_write_ascii_units(writer, ta_text(name));
    ta_write_ascii_units(writer, ta_text("]"));
    return true;
}

static bool ta_write_callable_text(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_writer *writer)
{
    ta_bytes name = {0};
    if (ta_tag_kind(receiver.bits) == TA_NATIVE) {
        uint32_t id = (uint32_t)receiver.bits;
        if (!id || id >= TA_NATIVE_COUNT) return false;
        name = ta_text(ta_native_methods[id].name);
    } else if (state->module->source_text && !ta_bound_at(state, receiver)) {
        uint32_t slot = ta_function_target(state, ta_unpack_scalar(receiver));
        ta_bytes source = state->module->source_text[slot];
        if (source.length) {
            ta_buffer *out = writer->output;
            ta_buffer tail = {out->data + out->length, out->capacity - out->length, 0};
            ta_tinyscript_status status = ta_tinyscript_decode_utf8(source, &tail);
            if (status == TA_TINYSCRIPT_LIMIT) writer->failed = true;
            out->length += tail.length;
            return status != TA_TINYSCRIPT_INVALID;
        }
    }
    ta_write_ascii_units(writer, ta_text("function "));
    ta_write_ascii_units(writer, name);
    ta_write_ascii_units(writer, ta_text("() { [native code] }"));
    return true;
}

static bool ta_write_value_text(ta_tinyscript_invocation *state, ta_binary64 value, ta_writer *writer)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_RECORD) {
        if (!ta_record_primitive(state, ta_record_at(state, ta_unpack_scalar(value)), TA_HINT_STRING, &value)) return false;
        kind = ta_tag_kind(value.bits);
    }
    if (kind == TA_BOXED_PRIMITIVE_TEXT) {
        const ta_binary64 *boxed = ta_boxed_primitive(state, ta_pack_value(TA_RECORD, ta_unpack_scalar(value)));
        if (!boxed) return false;
        value = *boxed;
        kind = ta_tag_kind(value.bits);
    }
    double scalar = ta_unpack_scalar(value);
    const char *text;
    switch (kind) {
        case TA_NUMBER: {
            uint8_t digits[32];
            size_t length = ta_number_ascii(scalar, digits);
            ta_write_ascii_units(writer, (ta_bytes){digits, length});
            return true;
        }
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(state, scalar, &view)) return false;
            ta_write(writer, view.units);
            return true;
        }
        case TA_SYMBOL: {
            ta_symbol symbol;
            if (!ta_read_symbol(state, scalar, &symbol)) return false;
            ta_write_ascii_units(writer, ta_text("Symbol("));
            if (ta_tag_kind(symbol.description) == TA_STRING) {
                ta_string_view description;
                if (!ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = symbol.description}), &description)) return false;
                ta_write(writer, description.units);
            }
            ta_write_ascii_units(writer, ta_text(")"));
            return true;
        }
        case TA_OBJECT_TAG_TEXT: return ta_write_object_tag(state, ta_pack_value(TA_RECORD, scalar), writer);
        case TA_NATIVE: case TA_FUNCTION: return ta_write_callable_text(state, value, writer);
        case TA_BIGINT:
            if (!ta_bigint_format(ta_bigint_at(state, scalar), 10, writer->output, true)) writer->failed = true;
            return true;
        case TA_NULL: text = "null"; break;
        case TA_VOID: text = "undefined"; break;
        case TA_BOOLEAN: text = scalar != 0 ? "true" : "false"; break;
        case TA_WEAK_REF: case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP:
        case TA_ITERATOR:
            return ta_identity_valid(state, kind, scalar) && ta_write_object_tag(state, value, writer);
        default: return false;
    }
    ta_write_ascii_units(writer, ta_text(text));
    return true;
}

static bool ta_finish_string(ta_tinyscript_invocation *state, ta_buffer *storage, size_t before)
{
    if (storage->length <= 2) {
        double ref = INT32_MIN;
        if (storage->length) ref += 1u + storage->data[0] + ((uint32_t)storage->data[1] << 8);
        state->managed.used = before;
        return ta_push(state, ref);
    }
    if (storage->length / 2 > INT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->managed.used += storage->length;
    storage->capacity = storage->length;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, storage->length}});
}

/* Write UTF-16 once into the free arena. Array traversal frames grow
 * towards the output from the opposite end and disappear on return. */
static bool ta_value_string(ta_tinyscript_invocation *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) == TA_STRING) return ta_push(state, ta_unpack_scalar(value));
    ta_arena *arena = &state->managed;
    size_t before = arena->used;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    size_t room = arena->capacity - arena->used;
    *storage = (ta_buffer){arena->data + arena->used, room, 0};
    ta_writer writer = {storage, false};
    ta_join_frame *frame = NULL;
    for (;;) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_RECORD) {
            if (!ta_record_primitive(state, ta_record_at(state, ta_unpack_scalar(value)), TA_HINT_STRING, &value))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            kind = ta_tag_kind(value.bits);
            if (kind == TA_SYMBOL) {
                arena->used = before;
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
            }
        }
        if (kind == TA_ARRAY || kind == TA_ERROR_TEXT) {
            const ta_array *array = NULL;
            const ta_record *error = NULL;
            if (kind == TA_ARRAY) array = ta_array_at(state, ta_unpack_scalar(value));
            else error = ta_record_at(state, ta_unpack_scalar(value));
            if (!array && !error) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            const ta_join_frame *ancestor = frame;
            while (ancestor && (array ? ancestor->array != array : ancestor->error != error)) ancestor = ancestor->parent;
            if (ancestor && error) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ancestor && (error || array->length)) {
                if ((array && array->length - 1 > (storage->capacity - storage->length) / 2) ||
                    storage->capacity - storage->length < sizeof *frame) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                uintptr_t end = (uintptr_t)(storage->data + storage->capacity - sizeof *frame);
                end -= end % _Alignof(ta_join_frame);
                if (end < (uintptr_t)(storage->data + storage->length)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                ta_join_frame *child = (ta_join_frame *)end;
                *child = (ta_join_frame){.parent = frame, .array = array, .error = error, .start = storage->length};
                frame = child;
                storage->capacity = end - (uintptr_t)storage->data;
            }
        } else if (kind == TA_SYMBOL && frame) {
            arena->used = before;
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        } else if (!frame || frame->error || (kind != TA_VOID && kind != TA_NULL)) {
            if (!ta_write_value_text(state, value, &writer)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        while (frame && frame->next == (frame->error ? 2u : frame->array->length)) {
            /* The separator is provisional until the message produces at least one unit. */
            if (frame->error && frame->after_name > frame->start && storage->length == frame->after_name + 4)
                storage->length = frame->after_name;
            frame = frame->parent;
            storage->capacity = frame ? (uintptr_t)frame - (uintptr_t)storage->data : room;
        }
        if (!frame) break;
        if (frame->error) {
            if (frame->next++ == 0) value = ta_error_field(state, frame->error, TA_FIELD_NAME, TA_ERROR_NAME_REFERENCE + TA_ERROR_ERROR);
            else {
                frame->after_name = storage->length;
                if (storage->length > frame->start) ta_write_ascii_units(&writer, ta_text(": "));
                value = ta_error_field(state, frame->error, TA_FIELD_MESSAGE, INT32_MIN);
            }
        } else {
            if (frame->next) ta_write(&writer, (ta_bytes){(const uint8_t *)",\0", 2});
            value.bits = ta_array_element(state, frame->array, frame->next++);
        }
        if (writer.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_finish_string(state, storage, before);
}

static bool ta_symbol_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 arg = state->values[--state->value_count];
    uint8_t kind = ta_tag_kind(arg.bits);
    if (intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION || intrinsic == TA_INTRINSIC_SYMBOL_KEY_FOR) {
        ta_symbol symbol;
        double ref = intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION ? arg.number : ta_unpack_scalar(arg);
        if (intrinsic == TA_INTRINSIC_SYMBOL_KEY_FOR && kind != TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.keyFor requires a Symbol");
        if (!ta_read_symbol(state, ref, &symbol))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        return ta_push_slot(state, (ta_binary64){.bits = intrinsic == TA_INTRINSIC_SYMBOL_DESCRIPTION || symbol.registered
            ? symbol.description : ta_tag_prefix(TA_VOID)});
    }
    bool registered = intrinsic == TA_INTRINSIC_SYMBOL_FOR;
    ta_symbol symbol = {.description = ta_tag_prefix(TA_VOID), .registered = registered};
    if (registered || kind != TA_VOID) {
        if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, arg)) return false;
        symbol.description = ta_pack_value(TA_STRING, ta_pop(state)).bits;
    }
    ta_object object = {.kind = TA_OBJECT_SYMBOL, .value.symbol = symbol};
    if (!registered) return ta_store_object(state, object);
    ta_map_pair pair = {.key = {.type = TA_STRING, .value = ta_unpack_scalar((ta_binary64){.bits = symbol.description})}};
    if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!state->symbols) {
        state->symbols = ta_allocate(&state->managed, sizeof *state->symbols, _Alignof(ta_ordered_table));
        if (!state->symbols) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *state->symbols = (ta_ordered_table){.mapped = true};
    }
    if (ta_map_get(state->symbols, &pair.key, &pair.value)) return ta_push(state, (double)pair.value);
    if (!ta_store_object(state, object)) return false;
    pair.value = (uint32_t)state->values[state->value_count - 1].number;
    return ta_map_put(state->symbols, &pair, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Invalid tagged handles are VM faults even when coercion would reject a
 * valid JavaScript value of the same kind. */
static bool ta_numeric_type_error(ta_tinyscript_invocation *state, ta_binary64 value, const char *reason)
{
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if ((kind == TA_SYMBOL && !ta_read_symbol(state, scalar, &(ta_symbol){0})) ||
        (kind == TA_BIGINT && !ta_bigint_at(state, scalar))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_language_error(state, TA_ERROR_TYPEERROR, reason);
}

static bool ta_value_convert(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 value = state->values[--state->value_count];
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if (kind == TA_RECORD) {
        if (!ta_record_primitive(state, ta_record_at(state, scalar), TA_HINT_NUMBER, &value)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        kind = ta_tag_kind(value.bits);
        scalar = ta_unpack_scalar(value);
    }
    if (kind == TA_ARRAY || kind == TA_ERROR_TEXT || kind == TA_BOXED_PRIMITIVE_TEXT) {
        if (!ta_value_string(state, value)) return false;
        scalar = ta_pop(state);
        kind = TA_STRING;
    }
    if (intrinsic == TA_INTRINSIC_VALUE_TO_BIGINT) {
        if (kind == TA_BIGINT) return ta_bigint_at(state, scalar) ? ta_push(state, scalar) : ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (kind == TA_VOID || kind == TA_NULL || kind == TA_SYMBOL)
            return ta_numeric_type_error(state, value, "Cannot convert value to BigInt");
        if (kind != TA_NUMBER && kind != TA_BOOLEAN && kind != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_push(state, scalar)) return false;
        return ta_convert_bigint(state, kind == TA_STRING ? TA_INTRINSIC_BIGINT_FROM_STRING : TA_INTRINSIC_BIGINT_FROM_NUMBER);
    }
    switch (kind) {
        case TA_NULL: case TA_NUMBER: case TA_BOOLEAN: return ta_push(state, scalar);
        case TA_VOID: case TA_FUNCTION: case TA_NATIVE: case TA_OBJECT_TAG_TEXT: case TA_WEAK_REF: case TA_WEAK_MAP: case TA_WEAK_SET: case TA_SET: case TA_MAP: case TA_ITERATOR: return ta_push(state, ta_binary64_nan());
        case TA_BIGINT:
            if (intrinsic == TA_INTRINSIC_VALUE_NUMERIC_PLUS) return ta_numeric_type_error(state, value, "Cannot convert BigInt to Number");
            if (!ta_push(state, scalar)) return false;
            return ta_convert_bigint(state, TA_INTRINSIC_BIGINT_TO_NUMBER);
        case TA_SYMBOL: return ta_numeric_type_error(state, value, "Cannot convert Symbol to Number");
        case TA_STRING: {
            ta_string_view text;
            if (!ta_string_view_at(state, scalar, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            double result;
            if (!ta_parse_number(text.units, TA_NUMBER_STRING, &result)) result = ta_binary64_nan();
            return ta_push(state, result);
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* Index lanes already use Number keys. A string aliases that lane exactly
 * when spelling the Number again returns the original string. */
static bool ta_compute_property_key(ta_tinyscript_invocation *state, ta_binary64 value, ta_key *key)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_RECORD) {
        if (!ta_record_primitive(state, ta_record_at(state, ta_unpack_scalar(value)), TA_HINT_STRING, &value))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert object to a property key");
        kind = ta_tag_kind(value.bits);
    }
    if (kind == TA_NUMBER) { *key = ta_index_key(value.number); return true; }
    if (kind == TA_SYMBOL) {
        *key = (ta_key){.type = TA_SYMBOL, .value = ta_unpack_scalar(value)};
        return ta_make_key(state, key) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!ta_value_string(state, value)) return false;
    double ref = ta_pop(state);
    ta_string_view text;
    if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (text.units.length) {
        unsigned first = text.units.data[0];
        if ((first >= '0' && first <= '9') || first == '-' || first == 'I' || first == 'N') {
            double number;
            if (!ta_parse_number(text.units, TA_NUMBER_STRING, &number)) number = ta_binary64_nan();
            uint8_t spelling[32];
            size_t length = ta_number_ascii(number, spelling);
            if (ta_equals_ascii(text.units, (ta_bytes){spelling, length})) {
                *key = ta_index_key(number);
                return true;
            }
        }
    }
    *key = (ta_key){.type = TA_STRING, .value = ref};
    return ta_make_key(state, key) || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* Literal string references name immutable UTF-16 records in the image.
 * Cache their canonical property keys once across all objects in a call. */
static bool ta_property_key(ta_tinyscript_invocation *state, ta_binary64 value, ta_key *key)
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

static void ta_invalidate_fields(ta_tinyscript_invocation *state)
{
    for (unsigned i = 0; i < TA_FIELD_CACHE_SIZE; ++i) state->fields[i].object = 0;
}

static bool ta_ancestor(const ta_tinyscript_invocation *state, ta_binary64 target, ta_binary64 current)
{
    while (ta_tag_kind(current.bits) != TA_NULL) {
        if (current.bits == target.bits) return true;
        current = ta_parent_ref(state, current);
    }
    return false;
}

static bool ta_prepare_parent_change(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent)
{
    return ta_function_properties(state, &object) && ta_function_properties(state, &parent);
}

static const char *ta_try_change_parent(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent)
{
    if (ta_parent_ref(state, object).bits == parent.bits) return NULL;
    ta_record *record = ta_callable(object) ? ta_cached_function_record(state, object) :
        ta_tag_kind(object.bits) == TA_RECORD ? ta_record_at(state, (uint32_t)object.bits) : NULL;
    if (record ? record->nonextensible : ta_array_at(state, (uint32_t)object.bits)->nonextensible)
        return "Cannot change the prototype of a non-extensible object";
    if (state->root && object.bits == ta_record_ref(state->root).bits)
        return "Object.prototype has an immutable prototype";
    if (ta_ancestor(state, object, parent)) return "Cyclic prototype";
    if (record) record->prototype = parent;
    else ta_array_at(state, (uint32_t)object.bits)->prototype = parent;
    ta_invalidate_fields(state);
    return NULL;
}

static bool ta_change_parent(ta_tinyscript_invocation *state, ta_binary64 object, ta_binary64 parent)
{
    if (!ta_prepare_parent_change(state, object, parent)) return false;
    const char *rejection = ta_try_change_parent(state, object, parent);
    return !rejection || ta_language_error(state, TA_ERROR_TYPEERROR, rejection);
}

/* A source declaration predicts a slot. Only its present own data property
 * can satisfy the prediction; ordinary lookup handles accessor sentinels. */
static uint64_t *ta_guarded_own_slot(ta_record *record, uint32_t slot, int32_t name, bool write)
{
    const ta_key *key;
    uint64_t *value;
    if (record->field_count == TA_RECORD_SHAPED) {
        if (slot >= record->compact.shape->count) return NULL;
        key = &record->compact.shape->keys[slot];
        value = ta_field_address(record, slot);
    } else if (record->field_count == TA_RECORD_TABLE) {
        ta_ordered_table *table = &record->properties;
        if (table->dense || slot >= table->used) return NULL;
        key = &table->entries[slot].key;
        value = &table->values[slot];
    } else {
        if (slot >= record->field_count) return NULL;
        key = &record->fields[slot].key;
        value = &record->fields[slot].value;
    }
    if (key->type != TA_STRING || key->value != name || ta_tag_kind(*value) == 0 || ta_tag_kind(*value) == TA_ACCESSOR) return NULL;
    return write && (key->read_only || key->host_owned) ? NULL : value;
}

static uint32_t ta_regex_word(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

enum { TA_REGEX_SOURCE_GETTER = 1, TA_REGEX_FLAGS_GETTER };

static bool ta_parent_of(ta_tinyscript_invocation *, ta_binary64, ta_binary64 *);
static bool ta_get_primitive_prototype(ta_tinyscript_invocation *, uint8_t owner);

static bool ta_accessor_pair(const ta_tinyscript_invocation *state, uint64_t raw, ta_accessor_descriptor *out)
{
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        const ta_object *entry = ta_object_at(state, (uint32_t)raw, TA_OBJECT_ACCESSOR);
        if (!entry) return false;
        *out = entry->value.accessor;
        return true;
    }
    if (ta_tag_kind(raw) != 0) return false;
    bool parent = raw == ta_tag_prefix(0);
    unsigned get = parent ? TA_NATIVE_GET_OBJECT_PROTO : (uint32_t)raw == TA_REGEX_SOURCE_GETTER ?
        TA_NATIVE_GET_REGEXP_SOURCE : TA_NATIVE_GET_REGEXP_FLAGS;
    *out = (ta_accessor_descriptor){ta_pack_value(TA_NATIVE, get),
        parent ? ta_pack_value(TA_NATIVE, TA_NATIVE_SET_OBJECT_PROTO) : ta_pack_value(TA_VOID, 0)};
    return true;
}

/* Return through the compiler's ordinary WASM dispatcher. The receiver and
 * the assignment result survive suspension and collection in live VM lanes. */
typedef struct { ta_binary64 receiver, target, argument, result; bool setter; } ta_accessor_call;

static bool ta_enter_accessor(ta_tinyscript_invocation *state, const ta_accessor_call *call)
{
    if (!state->module->dispatch) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    const ta_prepared_function *fn = &state->module->functions[state->module->dispatch - 1];
    unsigned width = fn->type->count - 3u;
    if (call->setter && !width) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (call->setter && !ta_push_slot(state, call->result)) return false;
    if (!ta_push_slot(state, call->receiver) || !ta_push_slot(state, call->target)) return false;
    for (unsigned i = 0; i < width; ++i)
        if (!ta_push_slot(state, i == 0 && call->setter ? call->argument : ta_pack_value(TA_VOID, 0))) return false;
    if (!ta_push(state, call->setter) || !ta_start_frame(state, fn)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->frames[state->frame_count - 1].return_saved = call->setter;
    return true;
}

/* A primitive passed to its own conversion function already is the result.
 * Use the resolved function value: evaluating the argument may replace the
 * realm binding. All other calls enter the ordinary guest dispatcher. */
static bool ta_identity_conversion(ta_binary64 target, ta_binary64 arg)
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

static bool ta_call_unary(ta_tinyscript_invocation *state)
{
    ta_binary64 arg = state->values[--state->value_count];
    ta_binary64 target = state->values[--state->value_count];
    if (ta_identity_conversion(target, arg)) return ta_push_slot(state, arg);
    if (!state->module->dispatch) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    const ta_prepared_function *fn = &state->module->functions[state->module->dispatch - 1];
    if (fn->type->count < 4u) return ta_runtime_error(state, TA_TINYSCRIPT_INVALID);
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    if (!ta_push_slot(state, undef) || !ta_push_slot(state, target) || !ta_push_slot(state, arg)) return false;
    for (unsigned i = 4; i < fn->type->count; ++i)
        if (!ta_push_slot(state, undef)) return false;
    return ta_push(state, 1) && (ta_start_frame(state, fn) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT));
}

static bool ta_get_plan(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_accessor_call *call)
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

static bool ta_set_plan(ta_tinyscript_invocation *state, ta_accessor_call *call, ta_binary64 receiver,
                        ta_binary64 setter, ta_binary64 argument, ta_binary64 outcome)
{
    if (!call) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *call = (ta_accessor_call){.receiver = receiver, .target = setter, .argument = argument, .result = outcome, .setter = true};
    return ta_push_slot(state, outcome);
}

static bool ta_complete_access(ta_tinyscript_invocation *state, const ta_accessor_call *call)
{
    if (!call->target.bits) return true;
    --state->value_count;
    return ta_enter_accessor(state, call);
}

static bool ta_read_getter(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t *bits)
{
    if (*bits == ta_tag_prefix(0)) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NULL || kind == TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid __proto__ receiver");
        if (kind == TA_SYMBOL || kind == TA_BOOLEAN || kind == TA_STRING || kind == TA_NUMBER || kind == TA_BIGINT) {
            if (!ta_get_primitive_prototype(state, kind)) return false;
            *bits = ta_pack_value(TA_RECORD, ta_pop(state)).bits;
            return true;
        }
        ta_binary64 parent;
        if (!ta_parent_of(state, receiver, &parent)) return false;
        *bits = parent.bits;
        return true;
    }
    bool source = *bits == (ta_tag_prefix(0) | TA_REGEX_SOURCE_GETTER);
    if (!source && *bits != (ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER)) return true;
    if (ta_tag_kind(receiver.bits) != TA_RECORD)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
    if (receiver.bits == ta_pack_value(TA_RECORD, state->regexp_prototype).bits) {
        *bits = ta_pack_value(TA_STRING, source ? TA_FIELD_EMPTY_REGEX : INT32_MIN).bits;
        return true;
    }
    const ta_object *entry = ta_object_at(state, ta_unpack_scalar(receiver), TA_OBJECT_RECORD);
    if (!entry || !entry->value.ordinary.regexp)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
    uint32_t descriptor = entry->value.ordinary.regexp;
    *bits = ta_pack_value(TA_STRING, ta_regex_word(state->module->data.data + descriptor + (source ? 0u : 4u))).bits;
    return true;
}

static bool ta_read_field(ta_tinyscript_invocation *state, ta_field_read *read)
{
    ta_field_read *cached = &state->fields[(read->object ^ (uint32_t)read->name) % TA_FIELD_CACHE_SIZE];
    if (read->object && cached->object == read->object && cached->name == read->name) {
        read->value = cached->value;
        return true;
    }
    const ta_record *record = ta_record_at(state, read->object);
    if (!record) return false;
    if (record->field_count == TA_RECORD_SHAPED) {
        uint32_t i = ((uint32_t)read->name / 2) % TA_FIELD_CACHE_SIZE;
        if (state->layout_fields[i].layout == record->compact.shape->identity && state->layout_fields[i].name == read->name) {
            read->value = ta_field_value(record, state->layout_fields[i].slot);
            return true;
        }
    }
    if (record->field_count < TA_RECORD_TABLE) {
        for (uint32_t i = 0; i < record->field_count; ++i) {
            const ta_map_pair *field = &record->fields[i];
            if (field->key.type == TA_STRING && field->key.value == read->name) {
                read->value = field->value;
                return ta_read_getter(state, ta_record_ref(record), &read->value);
            }
        }
    }
    ta_key key;
    if (!ta_property_key(state, ta_pack_value(TA_STRING, read->name), &key)) return false;
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        uint32_t slot = ta_shape_find(shape, &key);
        if (slot < shape->count) {
            uint32_t i = ((uint32_t)read->name / 2) % TA_FIELD_CACHE_SIZE;
            state->layout_fields[i].layout = shape->identity;
            state->layout_fields[i].name = read->name;
            state->layout_fields[i].slot = slot;
            read->value = ta_field_value(record, slot);
            return true;
        }
    }
    read->value = ta_tag_prefix(TA_VOID);
    ta_record_lookup(state, record, &key, &read->value);
    if (!ta_read_getter(state, ta_record_ref(record), &read->value)) return false;
    /* Named writes invalidate this cache regardless of which ancestor owns
     * the property. Typed Array writes can change indices and length without
     * a named write; always read those two forms from their backing store. */
    if (key.type == TA_STRING && !ta_equals_ascii(key.tail, ta_text("length"))) *cached = *read;
    return true;
}

static unsigned ta_iterator_alias(uint8_t kind, const ta_key *key)
{
    if (key->type == TA_SYMBOL && (int32_t)key->bits == TA_WELL_KNOWN_ITERATOR) {
        switch (kind) {
            case TA_ARRAY: return TA_NATIVE_ARRAY_VALUES;
            case TA_SET: return TA_NATIVE_PROTO_SET_VALUES;
            case TA_MAP: return TA_NATIVE_PROTO_MAP_ENTRIES;
            case TA_STRING: return TA_NATIVE_PROTO_STRING_ITERATOR;
        }
    }
    if (kind == TA_SET && key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("keys")))
        return TA_NATIVE_PROTO_SET_VALUES;
    return 0;
}

static unsigned ta_member_function(const ta_tinyscript_invocation *state, uint8_t kind, const ta_key *key)
{
    unsigned alias = ta_iterator_alias(kind, key);
    if (alias) return alias;
    ta_string_view name;
    if (key->type != TA_STRING || !ta_string_view_at(state, key->value, &name)) return TA_NATIVE_INVALID;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    if (ta_same_property(key, &constructor))
        for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot)
            if (!ta_constructors[slot].error && ta_constructors[slot].kind == kind) return ta_constructors[slot].id;
    for (unsigned id = TA_NATIVE_ERROR_TOSTRING + 1; id < TA_NATIVE_COUNT; ++id) {
        if (id != TA_NATIVE_PROTO_STRING_ITERATOR && ta_native_methods[id].owner == kind &&
            ta_equal(name.units, (ta_bytes){ta_native_methods[id].units, ta_native_methods[id].length})) return id;
    }
    return TA_NATIVE_INVALID;
}

/* Skip Object.prototype names that an intermediate built-in prototype
 * overrides. Object methods stay virtual until code requests the prototype. */
static bool ta_inherited_method(const ta_tinyscript_invocation *state, ta_property_reference field, ta_binary64 *value)
{
    if (field.key->type != TA_STRING) return false;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    if (field.owner == TA_RECORD && ta_same_property(field.key, &constructor)) {
        if (state->root) return ta_record_own(state->root, field.key, &value->bits);
        *value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT);
        return true;
    }
    for (unsigned id = 1; id <= TA_NATIVE_PROPERTYISENUMERABLE; ++id) {
        ta_key name = ta_native_key(id);
        if (!ta_same_property(&name, field.key)) continue;
        if (id == TA_NATIVE_VALUEOF && !ta_object_type(field.owner)) return false;
        if (id == TA_NATIVE_TOSTRING && (!ta_object_type(field.owner) || field.owner == TA_ARRAY ||
            field.owner == TA_NATIVE || field.owner == TA_FUNCTION)) return false;
        if (state->root) return ta_record_own(state->root, field.key, &value->bits);
        *value = ta_pack_value(TA_NATIVE, id);
        return true;
    }
    return false;
}

static bool ta_ensure_root(ta_tinyscript_invocation *state);

static bool ta_array_prototype(ta_tinyscript_invocation *state)
{
    if (state->array_prototype) return ta_push(state, state->array_prototype);
    if (!ta_ensure_root(state) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    ta_array *array = ta_array_at(state, handle);
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (ta_native_methods[id].owner != TA_ARRAY) continue;
        ta_map_pair field = {.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id).bits};
        field.key.hidden = true;
        if (!ta_map_put(&array->elements, &field, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_map_pair iterator = {.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits};
    iterator.key.hidden = true;
    if (!ta_map_put(&array->elements, &iterator, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits};
    constructor.key.hidden = true;
    if (!ta_map_put(&array->elements, &constructor, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    array->prototype = ta_record_ref(state->root);
    state->array_prototype = handle;
    return ta_push(state, handle);
}

static bool ta_parent_of(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 *parent)
{
    if (ta_tag_kind(receiver.bits) == TA_ITERATOR && !ta_iterator_properties(state, &receiver)) return false;
    *parent = ta_parent_ref(state, receiver);
    if ((uint32_t)parent->bits) return true;
    if (ta_tag_kind(parent->bits) == TA_ARRAY) {
        if (!ta_array_prototype(state)) return false;
        *parent = ta_pack_value(TA_ARRAY, ta_pop(state));
    } else if (ta_tag_kind(parent->bits) == TA_RECORD) {
        if (!ta_ensure_root(state)) return false;
        *parent = ta_record_ref(state->root);
    }
    return true;
}

static bool ta_get_primitive_prototype(ta_tinyscript_invocation *state, uint8_t owner);

/* String exotic own indices name UTF-16 code units, even inside a
 * surrogate pair. Length and indices stay virtual and allocate no cells. */
static bool ta_string_property(ta_tinyscript_invocation *state, ta_binary64 receiver,
                               ta_binary64 name, bool write)
{
    if (write) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to a string primitive");
    ta_key key;
    ta_string_view string;
    if (!ta_property_key(state, name, &key) || !ta_string_view_at(state, ta_unpack_scalar(receiver), &string)) return false;
    size_t length = string.units.length / 2;
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    if (ta_text_index(string.units, &key)) {
        value = ta_unit_value(string.units, (size_t)key.value);
    } else if (key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"))) {
        value = ta_pack_value(TA_NUMBER, (double)length);
    } else {
        bool found;
        if (state->string_prototype) {
            found = ta_record_lookup(state, ta_record_at(state, state->string_prototype), &key, &value.bits);
        } else {
            unsigned id = ta_member_function(state, TA_STRING, &key);
            found = id != 0;
            if (found) value = ta_pack_value(TA_NATIVE, id);
            else found = ta_record_lookup(state, state->root, &key, &value.bits) ||
                ta_inherited_method(state, (ta_property_reference){TA_STRING, &key}, &value);
        }
        bool default_proto = !found && !state->root && key.type == TA_STRING &&
            ta_equal(key.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name});
        if (default_proto || value.bits == ta_tag_prefix(0)) {
            if (!ta_get_primitive_prototype(state, TA_STRING)) return false;
            value = ta_pack_value(TA_RECORD, ta_pop(state));
        }
    }
    return ta_push_slot(state, value);
}

/* Original intrinsic IDs are stable in WASM images. Once a prototype is
 * materialized its current property is captured before argument evaluation. */
static bool ta_builtin_override(ta_tinyscript_invocation *state)
{
    uint32_t intrinsic = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 receiver = state->values[--state->value_count];
    unsigned id = intrinsic < TA_ALL_INTRINSICS ? ta_intrinsics[intrinsic].native : 0;
    if (!id || ta_tag_kind(receiver.bits) != TA_STRING || ta_native_methods[id].owner != TA_STRING)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 value = {.bits = ta_tag_prefix(0)};
    if (state->string_prototype) {
        ta_key key = ta_native_key(id);
        value = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, ta_record_at(state, state->string_prototype), &key, &value.bits);
        if (value.bits == ta_pack_value(TA_NATIVE, id).bits) value.bits = ta_tag_prefix(0);
    }
    return ta_push_slot(state, value);
}

static bool ta_readonly_property(const ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key)
{
    if (!state->host_globals && !state->has_read_only_fields) return false;
    ta_binary64 holder;
    uint64_t value;
    if (!ta_chain_lookup(state, receiver, key, &value, &holder) || !(uint32_t)holder.bits) return false;
    if (ta_tag_kind(holder.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, (uint32_t)holder.bits);
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) return array->length_read_only;
        const ta_key *stored = ta_stored_key(&array->elements, key);
        return stored && stored->read_only;
    }
    if (!ta_callable(holder) && ta_tag_kind(holder.bits) != TA_RECORD) return false;
    const ta_key *stored = ta_own_key(ta_callable(holder) ? ta_cached_function_record(state, holder) : ta_record_at(state, (uint32_t)holder.bits), key);
    return stored && (stored->host_owned || stored->read_only);
}


/* Function identity and callability remain on the tagged function. Ordinary
 * descriptors live on a private record, shared by every alias in this realm. */
static bool ta_function_properties(ta_tinyscript_invocation *, ta_binary64 *);

static bool ta_property_access_raw(ta_tinyscript_invocation *state, uint32_t intrinsic, const ta_binary64 *actual, ta_accessor_call *call)
{
    bool has = intrinsic == TA_INTRINSIC_PROPERTY_HAS;
    bool write = intrinsic == TA_INTRINSIC_PROPERTY_WRITE;
    ta_binary64 value = {.bits = ta_tag_prefix(TA_VOID)};
    if (write) value = state->values[--state->value_count];
    ta_binary64 right = state->values[--state->value_count], left = state->values[--state->value_count];
    ta_binary64 receiver = has ? right : left, name = has ? left : right;
    ta_binary64 original = receiver;
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t owner = ta_tag_kind(receiver.bits);
    if (owner == TA_NULL || owner == TA_VOID || (has && !ta_object_type(owner)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid property receiver");
    ta_array *array = ta_tag_kind(receiver.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (!has && ta_tag_kind(receiver.bits) == TA_STRING)
        return ta_string_property(state, receiver, name, write);
    if (!has && (owner == TA_SYMBOL || owner == TA_BOOLEAN || owner == TA_NUMBER || owner == TA_BIGINT)) {
        ta_key key;
        if (!ta_property_key(state, name, &key)) return false;
        if (write) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to a primitive");
        if (!ta_get_primitive_prototype(state, owner)) return false;
        uint32_t prototype = (uint32_t)ta_pop(state);
        ta_record_lookup(state, ta_record_at(state, prototype), &key, &value.bits);
        if (value.bits == ta_tag_prefix(0)) value = ta_pack_value(TA_RECORD, prototype);
        return ta_push_slot(state, value);
    }
    if (!write && (ta_collection_type(owner) || ta_weak_collection_type(owner) || owner == TA_WEAK_REF)) {
        ta_key key;
        if (!ta_property_key(state, name, &key)) return false;
        if (ta_collection_type(owner) && key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("size"))) {
            if (has) return ta_push(state, 1);
            if (actual && ta_tag_kind(actual->bits) != owner)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid collection size receiver");
            const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(actual ? *actual : receiver), owner);
            return table && ta_push_slot(state, ta_pack_value(TA_NUMBER, table->size));
        }
        unsigned id = ta_member_function(state, owner, &key);
        bool found = id != 0;
        if (found) value = ta_pack_value(TA_NATIVE, id);
        else found = ta_inherited_method(state, (ta_property_reference){owner, &key}, &value);
        return has ? ta_push(state, found) : ta_push_slot(state, value);
    }
    if (ta_tag_kind(receiver.bits) == TA_NATIVE && !write) {
        uint32_t id = (uint32_t)receiver.bits;
        ta_key key;
        if (!id || id >= TA_NATIVE_COUNT || !ta_property_key(state, name, &key)) return false;
        bool length = key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"));
        bool named = key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("name"));
        bool inherited = !length && !named && ta_inherited_method(state, (ta_property_reference){owner, &key}, &value);
        if (has) return ta_push(state, length || named || inherited);
        if (length) return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_native_methods[id].arity));
        return ta_push_slot(state, named ? ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)id) : value);
    }
    if (!array && !record && intrinsic == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_STRING || kind == TA_BIGINT || kind == TA_SYMBOL)
            return ta_push_slot(state, (ta_binary64){.bits = ta_tag_prefix(TA_VOID)});
    }
    if (!array && !record) {
        if (!write) {
            ta_key key;
            if (!ta_property_key(state, name, &key)) return false;
            if (ta_inherited_method(state, (ta_property_reference){owner, &key}, &value)) return has ? ta_push(state, 1) : ta_push_slot(state, value);
        }
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    ta_map_pair pair = {.value = value.bits};
    if (!ta_property_key(state, name, &pair.key)) return false;
    if (write) {
        if (state->has_guest_accessors) {
            uint64_t raw;
            if (ta_chain_lookup(state, receiver, &pair.key, &raw, NULL) && ta_tag_kind(raw) == TA_ACCESSOR) {
                ta_accessor_descriptor accessor;
                if (!ta_accessor_pair(state, raw, &accessor)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (!ta_callable(accessor.set)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Property has no setter");
                return ta_set_plan(state, call, actual ? *actual : original, accessor.set, value, value);
            }
        }
        if (ta_readonly_property(state, receiver, &pair.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only property");
        uint64_t inherited;
        if (pair.key.type == TA_STRING && ta_equal(pair.key.tail, (ta_bytes){ta_proto_name, sizeof ta_proto_name}) &&
            ta_chain_lookup(state, receiver, &pair.key, &inherited, NULL) && inherited == ta_tag_prefix(0)) {
            uint8_t kind = ta_tag_kind(value.bits);
            if (kind == TA_NULL || kind == TA_RECORD || kind == TA_ARRAY || ta_callable(value)) {
                if (!ta_change_parent(state, original, value)) return false;
            } else if (ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            return ta_push_slot(state, value);
        }
    }
    if (record) {
        if (write) {
            if (!ta_put_data_field(state, record, &pair)) return false;
            ta_invalidate_fields(state);
        } else {
            bool found = ta_record_lookup(state, record, &pair.key, &value.bits);
            if (has) return ta_push(state, found);
            if (!ta_read_getter(state, actual ? *actual : receiver, &value.bits)) return false;
        }
        return ta_push_slot(state, value);
    }
    if (pair.key.type == TA_STRING && ta_equals_ascii(pair.key.tail, ta_text("length"))) {
        if (has) return ta_push(state, 1);
        if (!write) return ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length));
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        if (!ta_array_set_length(state, array, ta_pop(state))) return false;
        --state->value_count;
        return ta_push_slot(state, value);
    }
    if (write) {
        if (!ta_array_put(state, array, &pair)) return false;
        if (pair.key.type == TA_STRING) ta_invalidate_fields(state);
        double n = pair.key.value;
        if (pair.key.type == TA_NUMBER && n >= array->length && n < UINT32_MAX && (uint32_t)n == n)
            array->length = (uint32_t)n + 1;
    } else {
        bool found = ta_array_lookup(state, array, &pair.key, &value.bits);
        if (has) return ta_push(state, found);
        if (found && !ta_read_getter(state, actual ? *actual : receiver, &value.bits)) return false;
        if (intrinsic == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) {
            uint32_t id = (uint32_t)value.bits;
            if (found && ta_tag_kind(value.bits) == TA_NATIVE && id < TA_NATIVE_COUNT && ta_visitor_modes[id] &&
                ta_is_native_name(&pair.key, id))
                value.bits = ta_tag_prefix(0);
            else if (!found && pair.key.type == TA_STRING && ta_equals_ascii(pair.key.tail, ta_text("concat")) &&
                ta_ancestor(state, ta_pack_value(TA_ARRAY, state->array_prototype), receiver)) value.bits = ta_tag_prefix(0);
        }
    }
    return ta_push_slot(state, value);
}

static bool ta_property_access_plan(ta_tinyscript_invocation *state, uint32_t intrinsic,
                                    const ta_binary64 *actual, ta_accessor_call *call)
{
    ta_binary64 receiver = actual ? *actual : state->values[state->value_count - 2];
    if (!ta_property_access_raw(state, intrinsic, actual, call)) return false;
    return intrinsic == TA_INTRINSIC_PROPERTY_HAS || intrinsic == TA_INTRINSIC_PROPERTY_WRITE ||
        ta_get_plan(state, receiver, call);
}

static bool ta_property_access_on(ta_tinyscript_invocation *state, uint32_t intrinsic, const ta_binary64 *actual)
{
    return ta_property_access_plan(state, intrinsic, actual, NULL);
}

static bool ta_vm_property_on(ta_tinyscript_invocation *state, uint32_t intrinsic, const ta_binary64 *actual)
{
    ta_accessor_call call = {0};
    return ta_property_access_plan(state, intrinsic, actual, &call) && ta_complete_access(state, &call);
}

static bool ta_property_access(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    return ta_property_access_on(state, intrinsic, NULL);
}

/* New call frames report a limit for an oversized list. Older images
 * used a truncating import and keep that behavior. */
static bool ta_argument_length(ta_tinyscript_invocation *state, bool checked)
{
    uint32_t width = checked ? (uint32_t)(int32_t)ta_pop(state) : TA_SOURCE_PARAMETERS;
    if (width > TA_SOURCE_PARAMETERS) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 list = state->values[--state->value_count];
    if (!ta_function_properties(state, &list)) return false;
    uint8_t kind = ta_tag_kind(list.bits);
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Argument list must be an object");
    double length = 0;
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        length = array->length;
    } else if (kind == TA_RECORD) {
        if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_LENGTH)) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ) ||
            !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        length = ta_pop(state);
    }
    /* Other supported built-ins have no indexed data properties. */
    if (checked && length >= (double)width + 1) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t retained = !(length > 0) ? 0 : length >= width ? width : (uint32_t)length;
    return ta_push(state, retained);
}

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

static ta_map_pair ta_fixed_property(int32_t name, uint64_t value)
{
    return (ta_map_pair){.key = {.type = TA_STRING, .value = name, .hidden = name == TA_FIELD_LENGTH || name == TA_FIELD_NAME}, .value = value};
}

static bool ta_own_source_for(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_own_source *source)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    switch (kind) {
        case TA_RECORD: {
            const ta_record *record = ta_record_at(state, ref);
            if (!record) return false;
            if (record->string_indices) {
                source->string.units = ((const ta_string_box *)record)->units;
                source->indices = (uint32_t)(source->string.units.length / 2);
            }
            if (record->field_count == TA_RECORD_SHAPED) {
                source->compact = record;
                source->slots = record->compact.shape->count;
            } else if (record->field_count == TA_RECORD_TABLE) source->table = &record->properties;
            else {
                source->named = record->field_count;
                ta_copy(source->fixed, record->fields, source->named * sizeof *source->fixed);
            }
            break;
        }
        case TA_ARRAY: {
            const ta_array *array = ta_array_at(state, ref);
            if (!array) return false;
            source->table = &array->elements;
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH, ta_pack_value(TA_NUMBER, array->length).bits);
            break;
        }
        case TA_STRING:
            if (!ta_string_view_at(state, ref, &source->string)) return false;
            source->indices = (uint32_t)(source->string.units.length / 2);
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH, ta_pack_value(TA_NUMBER, source->indices).bits);
            break;
        case TA_NATIVE:
            if (ref < 1 || ref >= (double)TA_NATIVE_COUNT) return false;
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_LENGTH,
                ta_pack_value(TA_NUMBER, ta_native_methods[(unsigned)ref].arity).bits);
            source->fixed[source->named++] = ta_fixed_property(TA_FIELD_NAME, ta_pack_value(TA_STRING, (double)TA_NATIVE_NAME_REFERENCE + ref).bits);
            break;
        case TA_WEAK_REF: return ta_object_at(state, ref, TA_OBJECT_WEAK_REF) != NULL;
        case TA_WEAK_MAP: case TA_WEAK_SET: case TA_MAP: case TA_SET: return ta_table_at(state, ref, kind) != NULL;
        case TA_ITERATOR: return ta_iterator_object(state, ref) != NULL;
        case TA_BIGINT: return ta_bigint_at(state, ref) != NULL;
        case TA_SYMBOL: { ta_symbol symbol; return ta_read_symbol(state, ref, &symbol); }
        case TA_NUMBER: case TA_BOOLEAN: return true;
        default: return false;
    }
    if (source->table) source->slots = source->table->used;
    if (source->indices > UINT32_MAX - source->slots) return false;
    source->slots += source->indices;
    return source->slots <= UINT32_MAX - source->named;
}

static ta_map_pair ta_own_slot(const ta_own_source *s, uint32_t slot)
{
    if (slot < s->named) return s->fixed[slot];
    uint32_t i = slot - s->named;
    if (i < s->indices)
        return (ta_map_pair){.key = ta_index_key(i), .value = ta_unit_value(s->string.units, i).bits};
    i -= s->indices;
    if (s->compact) return (ta_map_pair){s->compact->compact.shape->keys[i], ta_field_value(s->compact, i)};
    if (s->table) {
        ta_key key = s->table->dense ? ta_index_key(i) : s->table->entries[i].key;
        return (ta_map_pair){.key = key, .value = s->table->values[i]};
    }
    return (ta_map_pair){0};
}

/* With data descriptors the reads have no effects. Copy storage directly;
 * the receiver's own-key enumeration supplies index/string/symbol order.
 * This avoids a temporary key vector, including for sparse arrays. */
static bool ta_needs_own_visits(const ta_tinyscript_invocation *state, ta_binary64 source)
{
    if (!state->has_guest_accessors) return false;
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, (uint32_t)source.bits);
        return array && array->has_own_accessors;
    }
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)source.bits) :
        ta_callable(source) ? ta_cached_function_record(state, source) : NULL;
    return record && record->has_own_accessors;
}

typedef struct { uint32_t handle; ta_binary64 result; } ta_property_output;
static bool ta_begin_own_visits(ta_tinyscript_invocation *, ta_binary64, uint32_t, ta_property_output);

static bool ta_object_spread(ta_tinyscript_invocation *state)
{
    ta_binary64 value = state->values[--state->value_count];
    ta_record *target = ta_record_at(state, state->values[state->value_count - 1].number);
    if (!target) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_VOID || kind == TA_NULL) return true;
    if (ta_needs_own_visits(state, value)) {
        --state->value_count;
        return ta_begin_own_visits(state, value, TA_INTRINSIC_OBJECT_SPREAD, (ta_property_output){target->identity, {.number = target->identity}});
    }
    ta_own_source source = {0};
    if (!ta_own_source_for(state, value, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t slot = 0; slot < source.named + source.slots; ++slot) {
        ta_map_pair property = ta_own_slot(&source, slot);
        if (!property.key.type || property.key.hidden) continue;
        if (ta_tag_kind(property.value) == TA_ACCESSOR) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        property.key.read_only = property.key.permanent = property.key.host_owned = false;
        if (!ta_record_store(target, &property, &state->managed, true)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    ta_invalidate_fields(state);
    return true;
}

enum { TA_SKIP_KEY, TA_INDEX_KEY, TA_TEXT_KEY, TA_SYMBOL_KEY };
static unsigned ta_own_group(const ta_key *key, uint32_t op)
{
    if (!key->type || (key->hidden && op <= TA_INTRINSIC_OBJECT_ENTRIES)) return TA_SKIP_KEY;
    if (key->type == TA_SYMBOL) return op == TA_INTRINSIC_OBJECT_SYMBOLS || op == TA_INTRINSIC_REFLECT_KEYS ? TA_SYMBOL_KEY : TA_SKIP_KEY;
    if (op == TA_INTRINSIC_OBJECT_SYMBOLS) return TA_SKIP_KEY;
    double n = key->value;
    if (key->type == TA_NUMBER && n >= 0 && n < UINT32_MAX && (uint32_t)n == n) return TA_INDEX_KEY;
    return TA_TEXT_KEY;
}

/* Data properties have no read effects. Visit only present indices, even
 * when a sparse input has a length of several billion. An array-like
 * record may inherit indices, in which case the nearest owner wins. */
static bool ta_concat_item(ta_tinyscript_invocation *state)
{
    ta_binary64 item = state->values[--state->value_count];
    double destination = ta_pop(state);
    ta_array *out = ta_array_at(state, destination);
    uint8_t kind = ta_tag_kind(item.bits);
    const ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(item)) : NULL;
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(item)) : NULL;
    if (!out || (kind == TA_ARRAY && !array) || (kind == TA_RECORD && !record))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key protocol = ta_protocol_key(TA_WELL_KNOWN_ISCONCATSPREADABLE);
    uint64_t flag;
    bool spread = array != NULL;
    if ((array ? ta_array_lookup(state, array, &protocol, &flag) : ta_record_lookup(state, record, &protocol, &flag)) &&
        ta_tag_kind(flag) != TA_VOID) {
        if (!ta_push_slot(state, (ta_binary64){.bits = flag}) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        spread = ta_pop(state) != 0;
    }
    uint64_t base = ((uint64_t)out->concat_high << 32) + out->length;
    const uint64_t max_safe = UINT64_C(9007199254740991);
    uint64_t length = spread ? (array ? array->length : 0u) : 1u;
    if (spread && record) {
        ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
        ta_binary64 value;
        if (ta_record_lookup(state, record, &key, &value.bits)) {
            if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
            double n = ta_pop(state);
            if (n > 0) length = n >= (double)max_safe ? max_safe : (uint64_t)n;
        }
    }
    if (length > max_safe - base)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Concatenated length exceeds the safe integer range");
    uint64_t end = base + length;
    out->length = (uint32_t)end;
    out->concat_high = (uint32_t)(end >> 32);
    /* Once the final length cannot fit in an Array, the private result can
     * never escape. Later arguments can still throw during length coercion. */
    if (out->concat_high) return ta_push(state, destination);
    if (!spread) {
        ta_map_pair pair = {.key = ta_index_key((double)base), .value = item.bits};
        if (!ta_map_put(&out->elements, &pair, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return ta_push(state, destination);
    }
    bool inherited = false;
    do {
        ta_own_source source = {0};
        if (!ta_own_source_for(state, item, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        for (uint32_t i = 0; i < source.slots + source.named; ++i) {
            ta_map_pair p = ta_own_slot(&source, i);
            if (ta_own_group(&p.key, TA_INTRINSIC_REFLECT_KEYS) != TA_INDEX_KEY || p.key.value >= (double)length) continue;
            p.key = ta_index_key((double)base + p.key.value);
            if (inherited && ta_set_has(&out->elements, &p.key)) continue;
            if (!ta_map_put(&out->elements, &p, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        item = ta_parent_ref(state, item);
        while (!(uint32_t)item.bits && ta_tag_kind(item.bits) != TA_NULL) item = ta_parent_ref(state, item);
        inherited = true;
    } while (ta_tag_kind(item.bits) != TA_NULL);
    return ta_push(state, destination);
}

static void ta_sift_own_slots(uint64_t *slots, uint32_t count, uint32_t root)
{
    uint64_t value = slots[root];
    while (root < count / 2) {
        uint32_t child = root * 2 + 1;
        if (child + 1 < count && slots[child] < slots[child + 1]) ++child;
        if (value >= slots[child]) break;
        slots[root] = slots[child];
        root = child;
    }
    slots[root] = value;
}

typedef struct { uint64_t *slots; uint32_t count, consecutive; } ta_property_order;

static bool ta_order_properties(ta_tinyscript_invocation *state, const ta_own_source *source, uint32_t op,
                                ta_property_order *order)
{
    uint32_t counts[4] = {0}, limit = source->named + source->slots;
    bool sequential = source->table ? source->table->dense && !source->indices : !source->compact && source->slots != 0;
    /* An ordinary numeric key can follow a string wrapper's virtual prefix. */
    for (uint32_t i = 0; sequential && i < source->named; ++i)
        if (ta_own_group(&source->fixed[i].key, op) == TA_INDEX_KEY) sequential = false;
    if (sequential) {
        counts[op == TA_INTRINSIC_OBJECT_SYMBOLS ? TA_SKIP_KEY : TA_INDEX_KEY] = source->slots;
        for (uint32_t i = 0; i < source->named; ++i)
            ++counts[ta_own_group(&source->fixed[i].key, op)];
    } else {
        for (uint32_t i = 0; i < limit; ++i) {
            ta_map_pair pair = ta_own_slot(source, i);
            ++counts[ta_own_group(&pair.key, op)];
        }
    }
    uint32_t count = limit - counts[TA_SKIP_KEY];
    if (count > (state->managed.capacity - state->managed.used) / sizeof(uint64_t))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t *output = count ? ta_allocate(&state->managed, (size_t)count * sizeof *output, _Alignof(uint64_t)) : NULL;
    if (count && !output) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t next[] = {0, 0, counts[TA_INDEX_KEY], count - counts[TA_SYMBOL_KEY]};
    bool sorted = true;
    for (uint32_t i = 0; i < (sequential ? source->named : limit); ++i) {
        ta_map_pair pair = ta_own_slot(source, i);
        unsigned group = ta_own_group(&pair.key, op);
        if (!group) continue;
        uint64_t rank = i;
        if (group == TA_INDEX_KEY) {
            rank |= (uint64_t)(uint32_t)pair.key.value << 32;
            if (next[group] && output[next[group] - 1] > rank) sorted = false;
        }
        output[next[group]++] = rank;
    }
    if (!sorted) {
        uint32_t n = counts[TA_INDEX_KEY];
        for (uint32_t i = n / 2; i > 0; --i) ta_sift_own_slots(output, n, i - 1);
        for (uint32_t i = n; i > 1; --i) {
            uint64_t top = output[0]; output[0] = output[i - 1]; output[i - 1] = top;
            ta_sift_own_slots(output, i - 1, 0);
        }
    }
    *order = (ta_property_order){output, count, sequential ? counts[TA_INDEX_KEY] : 0};
    return true;
}

static ta_map_pair ta_ordered_own_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i)
{
    return ta_own_slot(source, i < order->consecutive ? i + source->named : (uint32_t)order->slots[i]);
}

static bool ta_enumerate(ta_tinyscript_invocation *state, uint32_t op)
{
    ta_binary64 receiver = state->values[--state->value_count];
    ta_own_source source = {0};
    if (ta_tag_kind(receiver.bits) == TA_VOID || ta_tag_kind(receiver.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot enumerate null or undefined");
    if ((op == TA_INTRINSIC_REFLECT_KEYS && !ta_object_type(ta_tag_kind(receiver.bits))) ||
        !ta_own_source_for(state, receiver, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_property_order order;
    if (!ta_order_properties(state, &source, op, &order)) return false;
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint64_t *output = order.slots;
    uint32_t count = order.count;
    for (uint32_t i = 0; i < count; ++i) {
        ta_map_pair p = ta_ordered_own_slot(&source, &order, i);
        if ((op == TA_INTRINSIC_OBJECT_VALUES || op == TA_INTRINSIC_OBJECT_ENTRIES) && ta_tag_kind(p.value) == TA_ACCESSOR)
            return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (op == TA_INTRINSIC_OBJECT_VALUES) { output[i] = p.value; continue; }
        ta_binary64 key = ta_pack_value(p.key.type, p.key.value);
        if (p.key.type == TA_NUMBER) {
            if (!ta_value_string(state, key)) return false;
            key = ta_pack_value(TA_STRING, ta_pop(state));
        }
        if (op == TA_INTRINSIC_OBJECT_ENTRIES) {
            if (!ta_iterator_pair(state, key.bits, p.value)) return false;
            key = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
        output[i] = key.bits;
    }
    *array = (ta_array){.length = count, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count, .values = output}};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array});
}

static bool ta_start_own_driver(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t destination, uint32_t keys, uint32_t op)
{
    if (!state->module->own_value_driver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_push_slot(state, source) && ta_push(state, destination) && ta_push(state, keys) && ta_push(state, op) &&
        (ta_start_frame(state, &state->module->functions[state->module->own_value_driver - 1]) ||
         ta_runtime_error(state, TA_TINYSCRIPT_LIMIT));
}

static bool ta_visit_source_keys(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t op, uint32_t destination)
{
    bool symbols = op == TA_INTRINSIC_OBJECT_SPREAD || op == TA_VISIT_DEFINE || op == TA_VISIT_ASSIGN_KEYS;
    if (!ta_push_slot(state, source) || !ta_enumerate(state, symbols && ta_object_type(ta_tag_kind(source.bits)) ?
            TA_INTRINSIC_REFLECT_KEYS : TA_INTRINSIC_OBJECT_NAMES)) return false;
    return ta_start_own_driver(state, source, destination, (uint32_t)ta_pop(state), op);
}

/* The caller's result stays below the void driver frame, already in its
 * required representation. A thrown getter unwinds it with the original call. */
static bool ta_begin_own_visits(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t op, ta_property_output output)
{
    if (!ta_push_slot(state, output.result)) return false;
    return ta_visit_source_keys(state, source, op, output.handle);
}

static bool ta_begin_values(ta_tinyscript_invocation *state, ta_binary64 source, uint32_t op, bool tagged, bool truth)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    uint32_t id = (uint32_t)ta_pop(state);
    ta_binary64 result = truth ? ta_pack_value(TA_BOOLEAN, 1) : tagged ? ta_pack_value(TA_ARRAY, id) : (ta_binary64){.number = id};
    return ta_begin_own_visits(state, source, op, (ta_property_output){id, result});
}

/* Staging lives in one private dense array. Row zero roots the target;
 * each following row retains the key, mask and every normalized field. */
static bool ta_begin_definitions(ta_tinyscript_invocation *state, ta_binary64 target, ta_binary64 descriptors, ta_binary64 result)
{
    if (!ta_object_type(ta_tag_kind(target.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Property target must be an object");
    if (ta_tag_kind(descriptors.bits) == TA_VOID || ta_tag_kind(descriptors.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected property descriptors");
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, target) ||
        !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    uint32_t log = (uint32_t)ta_pop(state);
    ta_array_at(state, log)->descriptor_log = true;
    return ta_begin_own_visits(state, descriptors, TA_VISIT_DEFINE, (ta_property_output){log, result});
}

static bool ta_collect_own_value(ta_tinyscript_invocation *state)
{
    ta_binary64 value = state->values[--state->value_count], name = state->values[--state->value_count];
    unsigned op = (unsigned)(int32_t)ta_pop(state);
    double id = ta_pop(state);
    if (op == TA_INTRINSIC_OBJECT_SPREAD) {
        ta_record *record = ta_record_at(state, id);
        ta_map_pair property = {.value = value.bits};
        if (!record || !ta_property_key(state, name, &property.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_record_store(record, &property, &state->managed, true)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_invalidate_fields(state);
        return true;
    }
    if (op == TA_INTRINSIC_OBJECT_ENTRIES) {
        if (!ta_iterator_pair(state, name.bits, value.bits)) return false;
        value = ta_pack_value(TA_ARRAY, ta_pop(state));
    } else if (op != TA_INTRINSIC_OBJECT_VALUES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push(state, id) || !ta_push_slot(state, value) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
    --state->value_count;
    return true;
}

typedef enum { TA_PROPERTY_INVALID, TA_PROPERTY_ABSENT, TA_PROPERTY_HIDDEN, TA_PROPERTY_ENUMERABLE } ta_own_attributes;

typedef struct { bool read_only, permanent; } ta_property_flags;

static ta_own_attributes ta_own_attributes_of(const ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key, ta_property_flags *flags)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    const ta_key *stored;
    if (kind == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ref);
        if (!record) return TA_PROPERTY_INVALID;
        stored = ta_own_key(record, key);
    } else if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ref);
        if (!array) return TA_PROPERTY_INVALID;
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) {
            flags->permanent = true;
            flags->read_only = array->length_read_only;
            return TA_PROPERTY_HIDDEN;
        }
        if (array->elements.dense) return ta_set_has(&array->elements, key) ? TA_PROPERTY_ENUMERABLE : TA_PROPERTY_ABSENT;
        stored = ta_stored_key(&array->elements, key);
    } else if (kind == TA_STRING) {
        flags->read_only = flags->permanent = true;
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text)) return TA_PROPERTY_INVALID;
        if (key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("length"))) return TA_PROPERTY_HIDDEN;
        return ta_text_index(text.units, key) ? TA_PROPERTY_ENUMERABLE : TA_PROPERTY_ABSENT;
    } else if (kind == TA_NATIVE || kind == TA_FUNCTION) {
        flags->read_only = true;
        if (!ta_identity_valid(state, kind, ref)) return TA_PROPERTY_INVALID;
        return key->type == TA_STRING && (ta_equals_ascii(key->tail, ta_text("length")) ||
            ta_equals_ascii(key->tail, ta_text("name"))) ? TA_PROPERTY_HIDDEN : TA_PROPERTY_ABSENT;
    } else {
        return TA_PROPERTY_ABSENT;
    }
    if (!stored) return TA_PROPERTY_ABSENT;
    *flags = (ta_property_flags){.read_only = stored->read_only || stored->host_owned,
        .permanent = stored->permanent || stored->host_owned};
    return stored->hidden ? TA_PROPERTY_HIDDEN : TA_PROPERTY_ENUMERABLE;
}

typedef struct { ta_binary64 receiver, name; } ta_property_query;

/* A shape is shared by all records with the same insertion history. Promote
 * only the edited record and publish its dictionary after every surviving
 * entry has been copied in its original order. */
static bool ta_remove_own_record(ta_tinyscript_invocation *state, ta_record *record, const ta_key *key)
{
    if (record->field_count == TA_RECORD_SHAPED) {
        const ta_record_shape *shape = record->compact.shape;
        ta_ordered_table table = {.mapped = true};
        for (uint32_t i = 0; i < shape->count; ++i) {
            if (ta_same_property(&shape->keys[i], key)) continue;
            ta_map_pair entry = {.key = shape->keys[i], .value = ta_field_value(record, i)};
            if (!ta_map_put(&table, &entry, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        record->properties = table;
        record->field_count = TA_RECORD_TABLE;
    } else if (record->field_count == TA_RECORD_TABLE) {
        if (ta_map_delete(&record->properties, key, &state->managed) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    } else {
        for (uint32_t i = 0; i < record->field_count; ++i) {
            if (!ta_same_property(&record->fields[i].key, key)) continue;
            for (uint32_t j = i + 1; j < record->field_count; ++j) record->fields[j - 1] = record->fields[j];
            --record->field_count;
            break;
        }
    }
    ta_invalidate_fields(state);
    return true;
}

static bool ta_delete_own(ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key, bool *deleted)
{
    if (!ta_function_properties(state, &receiver)) return false;
    ta_property_flags flags = {0};
    ta_own_attributes own = ta_own_attributes_of(state, receiver, key, &flags);
    if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *deleted = own == TA_PROPERTY_ABSENT || !flags.permanent;
    if (own == TA_PROPERTY_ABSENT || !*deleted) return true;
    if (ta_tag_kind(receiver.bits) == TA_RECORD)
        return ta_remove_own_record(state, ta_record_at(state, ta_unpack_scalar(receiver)), key);
    if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
        if (ta_map_delete(&array->elements, key, &state->managed) < 0) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_invalidate_fields(state);
        return true;
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
}

static bool ta_delete_property(ta_tinyscript_invocation *state, ta_property_query query, bool strict)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a property of null or undefined");
    ta_key key;
    bool deleted;
    if (!ta_property_key(state, query.name, &key) || !ta_delete_own(state, query.receiver, &key, &deleted)) return false;
    if (strict && !deleted) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a non-configurable property");
    return ta_push(state, deleted);
}

/* Object.hasOwn coerces its receiver before converting the key. Its two
 * prototype counterparts convert the key first. All three consult the same
 * own descriptor and never walk a prototype chain or iterate sparse arrays. */
static bool ta_own_test(ta_tinyscript_invocation *state, unsigned method, ta_property_query query)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    bool nullish = kind == TA_NULL || kind == TA_VOID;
    ta_key key;
    if ((!nullish || method != TA_NATIVE_STATIC_OBJECT_HASOWN) && !ta_property_key(state, query.name, &key)) return false;
    if (nullish) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot inspect properties of null or undefined");
    if (!ta_function_properties(state, &query.receiver)) return false;
    ta_own_attributes attributes = ta_own_attributes_of(state, query.receiver, &key, &(ta_property_flags){0});
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool result = method == TA_NATIVE_PROPERTYISENUMERABLE ? attributes == TA_PROPERTY_ENUMERABLE : attributes != TA_PROPERTY_ABSENT;
    return ta_push(state, result);
}

/* SameValue differs from strict equality only for numeric NaN and signed zero. */
static bool ta_same_value(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right)
{
    if (ta_tag_kind(left.bits) == TA_NUMBER && ta_tag_kind(right.bits) == TA_NUMBER) {
        bool same = left.bits == right.bits || (left.number != left.number && right.number != right.number);
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, same));
    }
    if (!ta_push_slot(state, left) || !ta_push_slot(state, right) || !ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
}

static bool ta_require_number(ta_tinyscript_invocation *, ta_binary64, double *);
static uint32_t ta_number_word(double);

static bool ta_number_predicate(ta_binary64 value, uint32_t predicate)
{
    if (ta_tag_kind(value.bits) != TA_NUMBER) return false;
    uint64_t magnitude = value.bits & (UINT64_MAX >> 1);
    uint64_t infinity = UINT64_C(0x7ff0000000000000);
    if (predicate == TA_NUMBER_ISFINITE) return magnitude < infinity;
    if (predicate == TA_NUMBER_ISNAN) return magnitude > infinity;
    unsigned exponent = (unsigned)(magnitude >> 52);
    if (magnitude == 0) return true;
    if (exponent < 1023 || exponent == 2047 || (predicate == TA_NUMBER_ISSAFEINTEGER && exponent >= 1076))
        return false;
    return exponent >= 1075 || (magnitude & ((UINT64_C(1) << (1075 - exponent)) - 1)) == 0;
}

static bool ta_ascii_value(ta_tinyscript_invocation *state, ta_bytes ascii)
{
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(&state->managed, ascii.length * 2, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){units, ascii.length * 2, 0};
    ta_writer writer = {storage, false};
    ta_write_ascii_units(&writer, ascii);
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, storage->length}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_radix_argument(ta_tinyscript_invocation *state, ta_binary64 arg, unsigned *out)
{
    if (ta_tag_kind(arg.bits) == TA_VOID) { *out = 10; return true; }
    double radix;
    if (!ta_require_number(state, arg, &radix)) return false;
    radix = ta_round_integral(TA_OP_F64_TRUNC, radix);
    if (!(radix >= 2 && radix <= 36))
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Radix must be between 2 and 36");
    *out = (unsigned)radix;
    return true;
}

static bool ta_bigint_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_binary64 arg)
{
    if (!ta_primitive_receiver(state, receiver, TA_BIGINT, &receiver)) return false;
    if (id == TA_NATIVE_PROTO_BIGINT_VALUEOF) return ta_push_slot(state, receiver);
    unsigned radix;
    if (!ta_radix_argument(state, arg, &radix)) return false;
    size_t before = state->managed.used;
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){state->managed.data + state->managed.used, state->managed.capacity - state->managed.used, 0};
    if (!ta_bigint_format(ta_bigint_at(state, ta_unpack_scalar(receiver)), radix, storage, true))
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_finish_string(state, storage, before) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_number_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_binary64 arg)
{
    if (!ta_primitive_receiver(state, receiver, TA_NUMBER, &receiver)) return false;
    double number = receiver.number;
    if (id == TA_NATIVE_PROTO_NUMBER_VALUEOF) return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
    if (id == TA_NATIVE_PROTO_NUMBER_TOSTRING) {
        unsigned radix;
        if (!ta_radix_argument(state, arg, &radix)) return false;
        uint8_t output[TA_RADIX_BYTES];
        size_t length = ta_number_radix(number, radix, output);
        return ta_ascii_value(state, (ta_bytes){output, length});
    }
    ta_number_format format = id == TA_NATIVE_PROTO_NUMBER_TOFIXED ? TA_NUMBER_FIXED :
                              id == TA_NATIVE_PROTO_NUMBER_TOPRECISION ? TA_NUMBER_PRECISION : TA_NUMBER_EXPONENTIAL;
    int precision = format == TA_NUMBER_FIXED ? 0 : -1;
    if (ta_tag_kind(arg.bits) != TA_VOID) {
        double digits;
        if (!ta_require_number(state, arg, &digits)) return false;
        digits = digits != digits ? 0 : ta_round_integral(TA_OP_F64_TRUNC, digits);
        bool finite = number < ta_binary64_infinity() && number > -ta_binary64_infinity();
        if (format == TA_NUMBER_FIXED || finite) {
            int minimum = format == TA_NUMBER_PRECISION ? 1 : 0;
            if (digits < minimum || digits > 100)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Number format precision out of range");
            precision = (int)digits;
        }
    }
    uint8_t output[TA_FORMAT_BYTES];
    size_t length = ta_format_number(number, format, precision, output);
    return ta_ascii_value(state, (ta_bytes){output, length});
}

static bool ta_numeric_global(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 arg, ta_binary64 second)
{
    double number;
    if (id == TA_NATIVE_GLOBAL_ISNAN || id == TA_NATIVE_GLOBAL_ISFINITE) {
        if (!ta_require_number(state, arg, &number)) return false;
        bool result = id == TA_NATIVE_GLOBAL_ISNAN ? number != number :
            number > -ta_binary64_infinity() && number < ta_binary64_infinity();
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, result));
    }
    if (ta_tag_kind(arg.bits) == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, arg)) return false;
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (id == TA_NATIVE_GLOBAL_PARSEINT) {
        if (!ta_require_number(state, second, &number)) return false;
        number = ta_parse_integer(text.units, ta_number_word(number));
    } else if (!ta_parse_number(text.units, TA_NUMBER_DECIMAL_PREFIX, &number)) number = ta_binary64_nan();
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, number));
}

static bool ta_invoke_text_method(ta_tinyscript_invocation *, uint32_t, ta_binary64, ta_binary64, ta_binary64);

static bool ta_invoke_collection_method(ta_tinyscript_invocation *, uint32_t, ta_binary64, ta_binary64, ta_binary64);

/* Use the free end of the managed arena while transforming. A malformed
 * escape can throw without committing the partially produced output. */
static bool ta_invoke_escape(ta_tinyscript_invocation *state, ta_escape_operation operation, ta_binary64 argument)
{
    if (ta_tag_kind(argument.bits) == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, argument)) return false;
    double reference = ta_pop(state);
    ta_string_view source;
    if (!ta_string_view_at(state, reference, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_arena *arena = &state->managed;
    ta_buffer result = {arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_tinyscript_status status = operation == TA_LEGACY_ESCAPE || operation == TA_LEGACY_UNESCAPE ?
        ta_string_legacy_escape(operation, source.units, &result) : ta_string_uri(operation, source.units, &result);
    if (status == TA_TINYSCRIPT_INVALID) return ta_language_error(state, TA_ERROR_URIERROR, "Malformed URI");
    if (status != TA_TINYSCRIPT_OK || result.length / 2 > INT32_MAX)
        return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (result.length == 2) reference = (double)INT32_MIN + 1 + result.data[0] + ((uint32_t)result.data[1] << 8);
    else if (result.length) {
        arena->used += result.length;
        ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
        if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *storage = (ta_buffer){result.data, result.length, result.length};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, result.length}})) return false;
        reference = ta_pop(state);
    }
    return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
}

static bool ta_borrowed_tag(ta_tinyscript_invocation *state, ta_binary64 receiver)
{
    ta_arena *arena = &state->managed;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_writer writer = {storage, false};
    if (!ta_write_object_tag(state, receiver, &writer)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (writer.failed || storage->length / 2 > INT32_MAX) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    arena->used += storage->length;
    storage->capacity = storage->length;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, storage->length}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_prototype_test(ta_tinyscript_invocation *state, ta_binary64 parent, ta_binary64 candidate)
{
    uint8_t child_kind = ta_tag_kind(candidate.bits), parent_kind = ta_tag_kind(parent.bits);
    if (!ta_object_type(child_kind)) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    if (parent_kind == TA_NULL || parent_kind == TA_VOID)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid prototype receiver");
    return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_ancestor(state, parent, ta_parent_ref(state, candidate))));
}

static bool ta_instance_method(ta_tinyscript_invocation *state)
{
    ta_binary64 constructor = state->values[state->value_count - 1];
    if (!ta_object_type(ta_tag_kind(constructor.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Right operand of instanceof must be an object");
    if (!ta_push_slot(state, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_HASINSTANCE)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    ta_binary64 *method = &state->values[state->value_count - 1];
    ta_binary64 ordinary = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE);
    if (method->bits == ordinary.bits || ta_tag_kind(method->bits) == TA_NULL || ta_tag_kind(method->bits) == TA_VOID)
        *method = ta_bound_at(state, constructor) ? ordinary : ta_pack_value(TA_VOID, 0);
    return true;
}

static bool ta_ordinary_instance(ta_tinyscript_invocation *state)
{
    ta_binary64 constructor = state->values[--state->value_count];
    ta_binary64 candidate = state->values[--state->value_count];
    uint8_t kind = ta_tag_kind(constructor.bits);
    if (kind != TA_NATIVE && kind != TA_FUNCTION)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Right operand of instanceof is not callable");
    if (!ta_object_type(ta_tag_kind(candidate.bits))) return ta_push(state, 0);
    if (!ta_push_slot(state, constructor) || !ta_push_slot(state, ta_pack_value(TA_STRING, TA_FIELD_PROTOTYPE)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    ta_binary64 prototype = state->values[--state->value_count];
    if (!ta_object_type(ta_tag_kind(prototype.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor prototype must be an object");
    if (!ta_prototype_test(state, prototype, candidate)) return false;
    return ta_push(state, ta_unpack_scalar(state->values[--state->value_count]));
}

typedef struct { const ta_binary64 *values; uint32_t count; } ta_native_arguments;

static bool ta_generic_array_iterator(ta_tinyscript_invocation *state, ta_binary64 receiver, uint32_t mode)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array iterator requires a receiver");
    if (kind == TA_ARRAY) {
        if (!ta_push_slot(state, receiver) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
    } else {
        /* Borrowed array iterators read the receiver's current length on next,
         * including UTF-16 indices on primitive strings. */
        ta_iterator *it = ta_allocate(&state->managed, sizeof *it, _Alignof(ta_iterator));
        if (!it) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *it = (ta_iterator){.receiver = ta_unpack_scalar(receiver), .source = kind, .mode = (uint8_t)mode,
            .array_like = true, .current = ta_tag_prefix(TA_VOID)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ITERATOR, .value.iterator = it})) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
}

static bool ta_array_from_arguments(ta_tinyscript_invocation *state, ta_native_arguments args, bool constructor)
{
    uint32_t length = args.count, count = args.count;
    if (constructor && count == 1 && ta_tag_kind(args.values[0].bits) == TA_NUMBER) {
        double n = args.values[0].number;
        if (!(n >= 0 && n <= UINT32_MAX) || (uint32_t)n != n)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        length = (uint32_t)n;
        count = 0;
    }
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *array = (ta_array){.length = length, .elements = {.dense = true, .mapped = true,
        .used = count, .size = count, .capacity = count}};
    if (count) {
        array->elements.values = ta_allocate(&state->managed, (size_t)count * sizeof(uint64_t), _Alignof(uint64_t));
        if (!array->elements.values) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        for (uint32_t i = 0; i < count; ++i) array->elements.values[i] = args.values[i].bits;
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

static bool ta_array_like_length(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t *length)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = array->length;
    } else if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(receiver), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = text.units.length / 2;
    } else if (kind == TA_NATIVE) {
        uint32_t id = (uint32_t)receiver.bits;
        if (!id || id >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = ta_native_methods[id].arity;
    } else {
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : state->root;
        ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
        ta_binary64 field = ta_pack_value(TA_VOID, 0);
        ta_record_lookup(state, record, &key, &field.bits);
        double n;
        if (!ta_require_number(state, field, &n)) return false;
        *length = !(n > 0) ? 0 : n >= 9007199254740991.0 ? UINT64_C(9007199254740991) : (uint64_t)n;
    }
    return true;
}

/* Read a canonical integer index, including inherited data and UTF-16 code
 * units. The caller has already checked the bounds against ToLength. */
static bool ta_array_like_index(ta_tinyscript_invocation *state, ta_binary64 receiver, uint64_t index, uint64_t *out)
{
    if (!ta_function_properties(state, &receiver)) return false;
    uint8_t kind = ta_tag_kind(receiver.bits);
    double ref = ta_unpack_scalar(receiver);
    if (kind == TA_ARRAY) *out = ta_array_element(state, ta_array_at(state, ref), (double)index);
    else if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ref, &text) || index >= text.units.length / 2)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        const uint8_t *unit = text.units.data + (size_t)index * 2;
        *out = ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + unit[0] + (uint32_t)unit[1] * 256).bits;
    } else {
        const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ref) : state->root;
        ta_key key = ta_index_key((double)index);
        *out = ta_tag_prefix(TA_VOID);
        ta_record_lookup(state, record, &key, out);
    }
    return true;
}

/* These methods use Get semantics, including for holes. The replacement
 * supplied to with() completely bypasses the read at that index. */
static bool ta_array_copy_or_at(ta_tinyscript_invocation *state, unsigned id,
                                ta_binary64 receiver, ta_native_arguments args)
{
    uint64_t length;
    if (!ta_array_like_length(state, receiver, &length)) return false;
    uint64_t index = 0;
    ta_binary64 undef = ta_pack_value(TA_VOID, 0);
    if (id != TA_NATIVE_ARRAY_TO_REVERSED) {
        double n;
        if (!ta_require_number(state, args.count ? args.values[0] : undef, &n)) return false;
        if (n != n) n = 0;
        if (!length || n >= (double)length || n <= -(double)length - 1) {
            if (id == TA_NATIVE_ARRAY_AT) return ta_push_slot(state, undef);
            return ta_language_error(state, TA_ERROR_RANGEERROR, "Replacement index is out of range");
        }
        index = n <= -1 ? length - (uint64_t)(-n) : n >= 1 ? (uint64_t)n : 0;
        if (id == TA_NATIVE_ARRAY_AT) {
            ta_binary64 item;
            return ta_array_like_index(state, receiver, index, &item.bits) && ta_push_slot(state, item);
        }
    }
    if (length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    if (length > SIZE_MAX / sizeof(uint64_t)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_array *array = ta_allocate(&state->managed, sizeof *array, _Alignof(ta_array));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    uint32_t count = (uint32_t)length;
    *array = (ta_array){.length = count, .elements = {.mapped = true, .dense = true,
        .used = count, .size = count, .capacity = count}};
    if (count) {
        uint64_t *items = ta_allocate(&state->managed, (size_t)count * sizeof *items, _Alignof(uint64_t));
        if (!items) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        array->elements.values = items;
        for (uint32_t i = 0; i < count; ++i) {
            if (id == TA_NATIVE_ARRAY_WITH && i == index) items[i] = args.count > 1 ? args.values[1].bits : undef.bits;
            else if (!ta_array_like_index(state, receiver, id == TA_NATIVE_ARRAY_WITH ? i : count - i - 1, items + i))
                return false;
        }
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ARRAY, .value.array = array})) return false;
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
}

static bool ta_array_search_equal(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right,
                                  bool includes, bool *equal)
{
    uint8_t kind = ta_tag_kind(left.bits);
    if (kind != ta_tag_kind(right.bits)) { *equal = false; return true; }
    if (kind == TA_NUMBER) {
        *equal = left.number == right.number || (includes && left.number != left.number && right.number != right.number);
        return true;
    }
    if (left.bits == right.bits) { *equal = true; return true; }
    if (kind != TA_STRING && kind != TA_BIGINT) { *equal = false; return true; }
    if (!ta_push_slot(state, left) || !ta_push_slot(state, right) || !ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL)) return false;
    *equal = ta_pop(state) != 0;
    return true;
}

/* Data-only objects have no observable reads. Visit sparse storage instead
 * of stepping through up to 2^53 absent positions. A nearer descriptor
 * shadows its prototype even when the stored value is undefined. */
static ta_binary64 ta_data_parent(ta_tinyscript_invocation *state, ta_binary64 owner)
{
    ta_binary64 parent = ta_parent_ref(state, owner);
    while (!(uint32_t)parent.bits && ta_tag_kind(parent.bits) != TA_NULL) parent = ta_parent_ref(state, parent);
    return ta_tag_kind(parent.bits) == TA_NULL ? ta_pack_value(TA_VOID, 0) : parent;
}

static bool ta_shadowed_index(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 owner, const ta_key *key)
{
    while (receiver.bits != owner.bits) {
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_ARRAY && ta_set_has(&ta_array_at(state, ta_unpack_scalar(receiver))->elements, key)) return true;
        if (kind == TA_RECORD && ta_record_own(ta_record_at(state, ta_unpack_scalar(receiver)), key, &(uint64_t){0})) return true;
        receiver = ta_data_parent(state, receiver);
    }
    return false;
}

static bool ta_array_search(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver, ta_native_arguments args)
{
    bool reverse = id == TA_NATIVE_ARRAY_LAST_INDEX_OF;
    bool includes = id == TA_NATIVE_ARRAY_INCLUDES;
    ta_binary64 miss = includes ? ta_pack_value(TA_BOOLEAN, 0) : ta_pack_value(TA_NUMBER, -1);
    uint64_t length;
    if (!ta_array_like_length(state, receiver, &length)) return false;
    if (!length) return ta_push_slot(state, miss);
    uint64_t first = 0, end = length;
    if (args.count > 1) {
        double n;
        if (!ta_require_number(state, args.values[1], &n)) return false;
        if (n != n) n = 0;
        /* Clamp before converting so infinities and wide inputs never reach
         * a C integer cast. Negative fractions above -1 start at zero. */
        if (reverse && n <= -(double)length - 1) return ta_push_slot(state, miss);
        uint64_t k = n >= (double)length ? length : n <= -(double)length ? 0 :
            n <= -1 ? length - (uint64_t)(-n) : n >= 1 ? (uint64_t)n : 0;
        if (reverse) end = k < length ? k + 1 : length;
        else first = k;
    }
    if (first == end) return ta_push_slot(state, miss);
    ta_binary64 target = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint64_t present = 0, best = end;
    ta_binary64 owner = receiver;
    while (ta_tag_kind(owner.bits) != TA_VOID) {
        ta_own_source data = {0};
        if (!ta_own_source_for(state, owner, &data)) {
            if (ta_tag_kind(owner.bits) != TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        bool ordered = (data.table && data.table->dense) || ta_tag_kind(owner.bits) == TA_STRING;
        uint64_t low = ordered ? first : 0, high = ordered ? (end < data.slots ? end : data.slots) : (uint64_t)data.named + data.slots;
        for (uint64_t i = low; i < high; ++i) {
            uint64_t cursor = reverse && ordered ? high - 1 - (i - low) : i;
            ta_map_pair item = ta_own_slot(&data, (uint32_t)(ordered ? cursor + data.named : cursor));
            double key = item.key.value;
            if (item.key.type != TA_NUMBER || !(key >= (double)first && key < (double)end) || (double)(uint64_t)key != key) continue;
            if (ta_shadowed_index(state, receiver, owner, &item.key)) continue;
            ++present;
            bool matched;
            if (!ta_array_search_equal(state, target, (ta_binary64){.bits = item.value}, includes, &matched)) return false;
            if (!matched) continue;
            if (includes) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
            if (best == end || (reverse ? key > (double)best : key < (double)best)) best = (uint64_t)key;
            if (best == (reverse ? end - 1 : first) || (ordered && owner.bits == receiver.bits && high == end))
                return ta_push_slot(state, ta_pack_value(TA_NUMBER, (double)best));
        }
        /* Every position in this part of dense storage is an own property. */
        if (ordered && owner.bits == receiver.bits && high == end) break;
        owner = ta_data_parent(state, owner);
    }
    if (includes && ta_tag_kind(target.bits) == TA_VOID && present < end - first)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
    return ta_push_slot(state, best == end ? miss : ta_pack_value(TA_NUMBER, (double)best));
}

/* Array methods are generic. Borrowed calls on an ordinary object use its
 * ToLength and inherited data properties. Only arrays enforce uint32 length. */
static bool ta_array_mutate(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                            ta_native_arguments args)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    ta_array *array = kind == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
    ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    if (kind == TA_VOID || kind == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
    if (kind == TA_STRING || kind == TA_FUNCTION || kind == TA_NATIVE)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot change read-only length");
    if (!array && !record && ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);

    const double safe = 9007199254740991.0;
    ta_key length_key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t initial;
    if (!ta_array_like_length(state, receiver, &initial)) return false;
    double length = (double)initial;
    ta_binary64 result = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_ARRAY_APPEND) {
        if (length > safe - args.count) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array-like length exceeds safe integer");
        for (uint32_t i = 0; i < args.count; ++i) {
            ta_map_pair item = {.key = ta_index_key(length), .value = args.values[i].bits};
            if (ta_readonly_property(state, receiver, &item.key))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only index");
            if (array) {
                if (!ta_array_put(state, array, &item)) return false;
                if (length < UINT32_MAX) array->length = (uint32_t)length + 1;
            } else if (record) {
                if (!ta_put_data_field(state, record, &item)) return false;
            }
            ++length;
        }
        if (array && array->length_read_only)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Array length is read-only");
        if (array && length > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        result = ta_pack_value(TA_NUMBER, length);
    } else if (array) {
        return ta_push(state, ta_unpack_scalar(receiver)) && ta_array_instruction(state, TA_INTRINSIC_ARRAY_POP);
    } else if (record && length != 0) {
        ta_key key = ta_index_key(--length);
        ta_record_lookup(state, record, &key, &result.bits);
        bool deleted;
        if (!ta_delete_own(state, receiver, &key, &deleted)) return false;
        if (!deleted) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot delete a non-configurable property");
    }
    if (record) {
        if (ta_readonly_property(state, receiver, &length_key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to a read-only length");
        ta_map_pair field = {.key = length_key, .value = ta_pack_value(TA_NUMBER, length).bits};
        if (!ta_put_data_field(state, record, &field)) return false;
        ta_invalidate_fields(state);
    }
    return ta_push_slot(state, result);
}
static bool ta_effect(ta_tinyscript_invocation *, uint32_t);
/* Conversions have finished before copying. The native operand stack holds
 * one UTF-16 string reference per piece. A single piece can be returned
 * directly, including an immediate surrogate pair produced by fromCodePoint. */
static bool ta_join_text_parts(ta_tinyscript_invocation *state, uint32_t first)
{
    uint32_t count = state->value_count - first;
    if (count < 2) {
        double reference = count ? ta_pop(state) : (double)INT32_MIN;
        return ta_push_slot(state, ta_pack_value(TA_STRING, reference));
    }
    ta_arena *arena = &state->managed;
    size_t before = arena->used;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = (ta_buffer){arena->data + arena->used, arena->capacity - arena->used, 0};
    ta_writer output = {storage, false};
    for (uint32_t i = first; i < state->value_count; ++i) {
        ta_string_view text;
        if (!ta_string_view_at(state, state->values[i].number, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_write(&output, text.units);
    }
    if (output.failed) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    state->value_count = first;
    if (!ta_finish_string(state, storage, before)) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_string_codes(ta_tinyscript_invocation *state, ta_native_arguments args, bool points)
{
    uint32_t first = state->value_count;
    for (uint32_t i = 0; i < args.count; ++i) {
        double number;
        if (!ta_require_number(state, args.values[i], &number)) return false;
        uint32_t code;
        if (points) {
            if (!(number >= 0 && number <= 0x10ffff) || (uint32_t)number != number)
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid code point");
            code = (uint32_t)number;
        } else code = ta_number_word(number) & 0xffffu;
        if (!ta_push(state, (double)INT32_MIN + 1 + code)) return false;
    }
    return ta_join_text_parts(state, first);
}

static bool ta_string_concat_arguments(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_native_arguments args)
{
    uint32_t first = state->value_count;
    if (ta_tag_kind(receiver.bits) == TA_VOID || ta_tag_kind(receiver.bits) == TA_NULL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "String.concat requires a receiver");
    for (uint32_t i = 0; i <= args.count; ++i) {
        ta_binary64 value = i == 0 ? receiver : args.values[i - 1];
        if (ta_tag_kind(value.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, value)) return false;
    }
    return ta_join_text_parts(state, first);
}

static bool ta_record_operation(ta_tinyscript_invocation *, uint32_t);
static bool ta_bigint_width(ta_tinyscript_invocation *, bool);
static bool ta_box_object(ta_tinyscript_invocation *, ta_binary64, uint32_t);

/* Only JavaScript own properties are closed. Collection entries, iterator
 * cursors and other internal slots retain their normal mutation semantics. */
static bool ta_extensibility(ta_tinyscript_invocation *state, ta_binary64 argument, uint32_t method)
{
    bool prevent = method == TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS || method == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS;
    bool reflect = method == TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS || method == TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE;
    ta_binary64 target = argument;
    if (!ta_object_type(ta_tag_kind(target.bits))) {
        if (reflect) return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect requires an object");
        return ta_push_slot(state, prevent ? argument : ta_pack_value(TA_BOOLEAN, 0));
    }
    if (!ta_function_properties(state, &target)) return false;
    uint32_t id = (uint32_t)target.bits;
    bool *closed;
    switch (ta_tag_kind(target.bits)) {
        case TA_ARRAY: closed = &ta_array_at(state, id)->nonextensible; break;
        case TA_RECORD: closed = &ta_record_at(state, id)->nonextensible; break;
        case TA_NATIVE:
            if (!id || id >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            closed = &state->native_nonextensible[id];
            break;
        default:
            if (!id || id > state->object_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            closed = &state->objects[-(ptrdiff_t)id].nonextensible;
            break;
    }
    if (prevent) *closed = true;
    return ta_push_slot(state, prevent && !reflect ? argument : ta_pack_value(TA_BOOLEAN, prevent || !*closed));
}

/* SetIntegrityLevel never calls a getter. Walk the stored descriptors once.
 * When promotion replaces a shared shape, keep its original view until the
 * walk finishes. No guest code or collection runs inside these operations. */
static bool ta_integrity_level(ta_tinyscript_invocation *state, ta_binary64 argument, uint32_t method)
{
    bool modify = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_SEAL;
    bool freeze = method == TA_NATIVE_STATIC_OBJECT_FREEZE || method == TA_NATIVE_STATIC_OBJECT_ISFROZEN;
    if (!ta_object_type(ta_tag_kind(argument.bits)))
        return ta_push_slot(state, modify ? argument : ta_pack_value(TA_BOOLEAN, 1));
    if (!ta_extensibility(state, argument, modify ? TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS :
        TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE)) return false;
    bool extensible = (uint32_t)state->values[--state->value_count].bits != 0;
    if (!modify && extensible) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
    ta_binary64 target = argument;
    if (!ta_function_properties(state, &target)) return false;
    uint8_t kind = ta_tag_kind(target.bits);
    ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)target.bits) : NULL;
    ta_array *array = kind == TA_ARRAY ? ta_array_at(state, (uint32_t)target.bits) : NULL;
    ta_own_source source = {0};
    if (!ta_own_source_for(state, target, &source)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_record previous;
    if (source.compact && modify) {
        previous = *source.compact;
        source.compact = &previous;
    }
    for (uint32_t i = 0; i < source.slots + source.named; ++i) {
        ta_map_pair pair = ta_own_slot(&source, i);
        if (!pair.key.type) continue;
        if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_property_flags flags = {0};
        ta_own_attributes own = ta_own_attributes_of(state, target, &pair.key, &flags);
        if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        bool read_only = freeze && !ta_accessor_pair(state, pair.value, &(ta_accessor_descriptor){0});
        if (flags.permanent && (!read_only || flags.read_only)) continue;
        if (!modify) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        pair.key.permanent = true;
        pair.key.hidden = own == TA_PROPERTY_HIDDEN;
        pair.key.read_only = flags.read_only || read_only;
        if (record) {
            if (!ta_record_store(record, &pair, &state->managed, true)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (array) {
            if (i < source.named) array->length_read_only = true;
            else if (!ta_map_define(&array->elements, &pair, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (pair.key.read_only) state->has_read_only_fields = true;
        ta_invalidate_fields(state);
    }
    return ta_push_slot(state, modify ? argument : ta_pack_value(TA_BOOLEAN, 1));
}

static bool ta_static_operation(ta_tinyscript_invocation *state, unsigned intrinsic, ta_native_arguments args)
{
    unsigned width = ta_signatures[ta_intrinsics[intrinsic].type].count;
    for (unsigned i = 0; i < width; ++i)
        if (!ta_push_slot(state, i < args.count ? args.values[i] : ta_pack_value(TA_VOID, 0))) return false;
    if (intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N || intrinsic == TA_INTRINSIC_BIGINT_AS_UINT_N)
        return ta_bigint_width(state, intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N) &&
            ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    if (intrinsic >= TA_INTRINSIC_OBJECT_KEYS && intrinsic <= TA_INTRINSIC_OBJECT_SYMBOLS)
        return ta_enumerate(state, intrinsic) && ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
    if (!ta_record_operation(state, intrinsic)) return false;
    return intrinsic != TA_INTRINSIC_OBJECT_CREATE || ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

static bool ta_invoke_math_exact(ta_tinyscript_invocation *, uint32_t, ta_binary64, ta_binary64);
static bool ta_invoke_math_opcode(ta_tinyscript_invocation *, uint8_t, ta_native_arguments);

static bool ta_legacy_set_parent(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 parent)
{
    uint8_t kind = ta_tag_kind(receiver.bits), parent_kind = ta_tag_kind(parent.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a receiver");
    if (!ta_object_type(kind) || (!ta_object_type(parent_kind) && parent_kind != TA_NULL)) return true;
    if (!ta_function_properties(state, &receiver)) return false;
    kind = ta_tag_kind(receiver.bits);
    if ((kind != TA_ARRAY && kind != TA_RECORD) ||
        (parent_kind != TA_ARRAY && parent_kind != TA_RECORD && parent_kind != TA_NULL))
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_change_parent(state, receiver, parent);
}

/* Find flags and any setter without reading the property through [[Get]].
 * For data properties the receiver can differ from the descriptor holder. */
static bool ta_set_descriptor(ta_tinyscript_invocation *state, ta_binary64 owner, const ta_key *key,
                              ta_property_flags *flags, bool *found, ta_binary64 *setter)
{
    uint8_t kind = ta_tag_kind(owner.bits);
    if (ta_collection_type(kind) && key->type == TA_STRING && ta_equals_ascii(key->tail, ta_text("size"))) {
        *found = flags->read_only = true;
        return true;
    }
    ta_own_attributes own = ta_own_attributes_of(state, owner, key, flags);
    if (own == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *found = own != TA_PROPERTY_ABSENT;
    if (*found && (kind == TA_RECORD || kind == TA_ARRAY)) {
        uint64_t value;
        bool read = kind == TA_RECORD ? ta_record_own(ta_record_at(state, (uint32_t)owner.bits), key, &value) :
                                        ta_array_own(ta_array_at(state, (uint32_t)owner.bits), key, &value);
        if (!read) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_accessor_descriptor accessor;
        if (ta_accessor_pair(state, value, &accessor)) {
            flags->read_only = true;
            if (ta_callable(accessor.set)) *setter = accessor.set;
        }
    }
    return true;
}

/* Return a tagged Boolean for a data-property write or a callable to invoke
 * with the original receiver and value when an inherited setter is found. */
static bool ta_set_property_on(ta_tinyscript_invocation *state, ta_binary64 target, ta_binary64 receiver,
                               const ta_map_pair *property, ta_binary64 *result)
{
    *result = ta_pack_value(TA_BOOLEAN, 0);
    ta_binary64 holder = target, owner = receiver;
    bool same = holder.bits == owner.bits, found = false;
    for (;;) {
        if (!ta_function_properties(state, &holder)) return false;
        ta_property_flags flags = {0};
        if (!ta_set_descriptor(state, holder, &property->key, &flags, &found, result)) return false;
        if (found) {
            if (flags.read_only || ta_callable(*result)) return true;
            break;
        }
        if (!ta_parent_of(state, holder, &holder)) return false;
        if (ta_tag_kind(holder.bits) == TA_NULL) break;
        same = false;
    }
    if (!ta_object_type(ta_tag_kind(owner.bits))) return true;
    if (!ta_function_properties(state, &owner)) return false;
    if (!same) {
        ta_property_flags flags = {0};
        ta_binary64 ignored = ta_pack_value(TA_VOID, 0);
        if (!ta_set_descriptor(state, owner, &property->key, &flags, &found, &ignored)) return false;
        if (flags.read_only || ta_callable(ignored)) return true;
    }
    uint8_t kind = ta_tag_kind(owner.bits);
    if (kind == TA_RECORD) {
        ta_record *record = ta_record_at(state, (uint32_t)owner.bits);
        if (!found && record->nonextensible) return true;
        if (!ta_put_data_field(state, record, property)) return false;
    } else if (kind == TA_ARRAY) {
        ta_array *array = ta_array_at(state, (uint32_t)owner.bits);
        if (!found && array->nonextensible) return true;
        if (property->key.type == TA_STRING && ta_equals_ascii(property->key.tail, ta_text("length"))) {
            if (!ta_push_slot(state, (ta_binary64){.bits = property->value}) ||
                !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
            double n = ta_pop(state);
            if (!ta_array_length_number(n)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
            if (!ta_array_resize(array, (uint32_t)n)) {
                ta_invalidate_fields(state);
                return true; /* Higher indices were removed before the first permanent one. */
            }
        } else {
            bool extend = ta_array_index(&property->key) && property->key.value >= array->length;
            if (extend && array->length_read_only) return true;
            if (!ta_array_put(state, array, property)) return false;
            if (extend) array->length = (uint32_t)property->key.value + 1;
        }
    } else return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_invalidate_fields(state);
    *result = ta_pack_value(TA_BOOLEAN, 1);
    return true;
}

static bool ta_reflect_property(ta_tinyscript_invocation *state, uint32_t method, ta_native_arguments args, ta_accessor_call *call)
{
    ta_binary64 target = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 key = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    if (!ta_object_type(ta_tag_kind(target.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Reflect target must be an object");
    if (method == TA_NATIVE_STATIC_REFLECT_SET) {
        ta_binary64 value = args.count > 2 ? args.values[2] : ta_pack_value(TA_VOID, 0);
        ta_binary64 receiver = args.count > 3 ? args.values[3] : target;
        ta_map_pair property = {.value = value.bits};
        ta_binary64 result;
        if (!ta_property_key(state, key, &property.key) || !ta_set_property_on(state, target, receiver, &property, &result)) return false;
        if (result.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_SET_OBJECT_PROTO).bits) {
            if (!ta_legacy_set_parent(state, receiver, value)) return false;
            result = ta_pack_value(TA_BOOLEAN, 1);
        } else if (ta_callable(result)) return ta_set_plan(state, call, receiver, result, value, ta_pack_value(TA_BOOLEAN, 1));
        return ta_push_slot(state, result);
    }
    if (method == TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY) {
        if (!ta_delete_property(state, (ta_property_query){target, key}, false)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_GET) {
        const ta_binary64 *receiver = args.count >= 3 ? &args.values[2] : NULL;
        return ta_push_slot(state, target) && ta_push_slot(state, key) &&
               ta_property_access_plan(state, TA_INTRINSIC_PROPERTY_READ, receiver, call);
    }
    if (method == TA_NATIVE_STATIC_REFLECT_HAS) {
        if (!ta_push_slot(state, key) || !ta_push_slot(state, target) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_HAS)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_OWNKEYS) {
        if (!ta_push_slot(state, target) || !ta_enumerate(state, TA_INTRINSIC_REFLECT_KEYS)) return false;
        return ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state)));
    }
    if (method == TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF) {
        ta_binary64 parent;
        return ta_parent_of(state, target, &parent) && ta_push_slot(state, parent);
    }
    uint8_t kind = ta_tag_kind(key.bits);
    if (kind != TA_NULL && !ta_object_type(kind))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Prototype must be an object or null");
    if ((kind != TA_NULL && kind != TA_RECORD && kind != TA_ARRAY && !ta_callable(key)) ||
        (ta_tag_kind(target.bits) != TA_RECORD && ta_tag_kind(target.bits) != TA_ARRAY && !ta_callable(target)))
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_prepare_parent_change(state, target, key) &&
        ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_try_change_parent(state, target, key) == NULL));
}
static bool ta_define_property(ta_tinyscript_invocation *, unsigned, ta_native_arguments);
static bool ta_descriptors(ta_tinyscript_invocation *, unsigned, ta_property_query);


static bool ta_hidden_field(ta_tinyscript_invocation *, ta_record *, ta_key, ta_binary64);
static bool ta_make_bound(ta_tinyscript_invocation *, ta_binary64, ta_native_arguments);
static bool ta_ensure_error_prototype(ta_tinyscript_invocation *, unsigned);
static bool ta_error_cause(ta_tinyscript_invocation *, ta_record *, ta_binary64, ta_binary64 *);
static bool ta_error_operation(ta_tinyscript_invocation *, uint32_t);
static bool ta_invoke_error(ta_tinyscript_invocation *, unsigned, ta_native_arguments, ta_binary64);

static bool ta_invoke_native(ta_tinyscript_invocation *state, ta_binary64 receiver, ta_binary64 method,
                             ta_native_arguments args)
{
    ta_binary64 arg = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    ta_binary64 second = args.count > 1 ? args.values[1] : ta_pack_value(TA_VOID, 0);
    const ta_record *record = ta_tag_kind(receiver.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(receiver)) : NULL;
    uint32_t id = (uint32_t)method.bits;
    if (ta_tag_kind(method.bits) != TA_NATIVE) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    if (!id || id >= TA_NATIVE_COUNT)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned error = ta_constructors[ta_constructor_slots[id]].error;
    if (error) return ta_invoke_error(state, error, args, ta_pack_value(TA_VOID, 0));
    if (id == TA_NATIVE_STATIC_ERROR_ISERROR)
        return ta_push_slot(state, arg) && ta_error_operation(state, TA_INTRINSIC_ERROR_IS_ERROR) &&
            ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    if (ta_static_intrinsics[id]) return ta_static_operation(state, ta_static_intrinsics[id], args);
    if (id == TA_NATIVE_PROTO_FUNCTION_TOSTRING) {
        if (!ta_callable(receiver)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Function.toString requires a callable");
        return ta_value_string(state, receiver) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
    }
    if (id == TA_NATIVE_PROTO_FUNCTION_BIND) return ta_make_bound(state, receiver, args);
    if (id == TA_NATIVE_GLOBAL_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (id == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    if (id == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) {
        if (!ta_callable(receiver)) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 0));
        if (!ta_push_slot(state, arg) || !ta_push_slot(state, receiver) || !ta_ordinary_instance(state)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (ta_math_function_opcodes[id]) return ta_invoke_math_opcode(state, ta_math_function_opcodes[id], args);
    switch (id) {
        case TA_NATIVE_STATIC_OBJECT_FREEZE: case TA_NATIVE_STATIC_OBJECT_ISFROZEN:
        case TA_NATIVE_STATIC_OBJECT_SEAL: case TA_NATIVE_STATIC_OBJECT_ISSEALED:
            return ta_integrity_level(state, arg, id);
        case TA_NATIVE_STATIC_OBJECT_ISEXTENSIBLE: case TA_NATIVE_STATIC_OBJECT_PREVENTEXTENSIONS:
        case TA_NATIVE_STATIC_REFLECT_ISEXTENSIBLE: case TA_NATIVE_STATIC_REFLECT_PREVENTEXTENSIONS:
            return ta_extensibility(state, arg, id);
        case TA_NATIVE_STATIC_MATH_RANDOM: return ta_effect(state, TA_INTRINSIC_RANDOM_NEXT);
        case TA_NATIVE_STATIC_REFLECT_SET: case TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY: case TA_NATIVE_STATIC_REFLECT_GET: case TA_NATIVE_STATIC_REFLECT_HAS: case TA_NATIVE_STATIC_REFLECT_OWNKEYS:
        case TA_NATIVE_STATIC_REFLECT_GETPROTOTYPEOF: case TA_NATIVE_STATIC_REFLECT_SETPROTOTYPEOF:
            return ta_reflect_property(state, id, args, NULL);
        case TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY: case TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY:
            return ta_define_property(state, id, args);
        case TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTOR:
        case TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTORS:
        case TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR:
            return ta_descriptors(state, id, (ta_property_query){arg, second});
        case TA_NATIVE_GET_OBJECT_PROTO: case TA_NATIVE_GET_REGEXP_SOURCE: case TA_NATIVE_GET_REGEXP_FLAGS: {
            uint32_t getter = id == TA_NATIVE_GET_OBJECT_PROTO ? 0u :
                id == TA_NATIVE_GET_REGEXP_SOURCE ? TA_REGEX_SOURCE_GETTER : TA_REGEX_FLAGS_GETTER;
            uint64_t value = ta_tag_prefix(0) | getter;
            return ta_read_getter(state, receiver, &value) && ta_push_slot(state, (ta_binary64){.bits = value});
        }
        case TA_NATIVE_SET_OBJECT_PROTO:
            return ta_legacy_set_parent(state, receiver, arg) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        case TA_NATIVE_STATIC_STRING_FROMCHARCODE: return ta_string_codes(state, args, false);
        case TA_NATIVE_STATIC_STRING_FROMCODEPOINT: return ta_string_codes(state, args, true);
        case TA_NATIVE_PROTO_STRING_CONCAT: return ta_string_concat_arguments(state, receiver, args);
        case TA_NATIVE_GLOBAL_SYMBOL: case TA_NATIVE_STATIC_SYMBOL_FOR:
            return ta_push_slot(state, arg) &&
                   ta_symbol_operation(state, id == TA_NATIVE_GLOBAL_SYMBOL ? TA_INTRINSIC_SYMBOL_NEW : TA_INTRINSIC_SYMBOL_FOR) &&
                   ta_push_slot(state, ta_pack_value(TA_SYMBOL, ta_pop(state)));
        case TA_NATIVE_GET_ARRAY_SPECIES: return ta_push_slot(state, receiver);
        case TA_NATIVE_STATIC_SYMBOL_KEYFOR:
            return ta_push_slot(state, arg) && ta_symbol_operation(state, TA_INTRINSIC_SYMBOL_KEY_FOR);
        case TA_NATIVE_PROTO_SYMBOL_VALUEOF: case TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE:
        case TA_NATIVE_PROTO_SYMBOL_TOSTRING: case TA_NATIVE_GET_SYMBOL_DESCRIPTION: {
            ta_binary64 symbol;
            if (!ta_primitive_receiver(state, receiver, TA_SYMBOL, &symbol)) return false;
            if (id == TA_NATIVE_GET_SYMBOL_DESCRIPTION)
                return ta_push(state, ta_unpack_scalar(symbol)) && ta_symbol_operation(state, TA_INTRINSIC_SYMBOL_DESCRIPTION);
            if (id == TA_NATIVE_PROTO_SYMBOL_TOSTRING)
                return ta_value_string(state, symbol) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
            return ta_push_slot(state, symbol);
        }
        case TA_NATIVE_GLOBAL_BOOLEAN:
            return ta_push_slot(state, arg) && ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH) &&
                   ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
        case TA_NATIVE_PROTO_BOOLEAN_VALUEOF: case TA_NATIVE_PROTO_BOOLEAN_TOSTRING: {
            ta_binary64 value;
            if (!ta_primitive_receiver(state, receiver, TA_BOOLEAN, &value)) return false;
            if (id == TA_NATIVE_PROTO_BOOLEAN_VALUEOF) return ta_push_slot(state, value);
            return ta_value_string(state, value) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        }
        case TA_NATIVE_GLOBAL_NUMBER:
            if (!args.count) return ta_push_slot(state, ta_pack_value(TA_NUMBER, 0));
            return ta_push_slot(state, arg) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER) &&
                ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_pop(state)));
        case TA_NATIVE_GLOBAL_STRING:
            if (!args.count) return ta_push_slot(state, ta_pack_value(TA_STRING, INT32_MIN));
            return ta_value_string(state, arg) && ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        case TA_NATIVE_GLOBAL_BIGINT:
            return ta_push_slot(state, arg) && ta_value_convert(state, TA_INTRINSIC_VALUE_TO_BIGINT) &&
                ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
        case TA_NATIVE_GLOBAL_OBJECT: return ta_box_object(state, arg, TA_BOX_TO_OBJECT);
        case TA_NATIVE_GLOBAL_ARRAY: return ta_array_from_arguments(state, args, true);
        case TA_NATIVE_STATIC_ARRAY_OF: return ta_array_from_arguments(state, args, false);
        case TA_NATIVE_STATIC_ARRAY_ISARRAY: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_tag_kind(arg.bits) == TA_ARRAY));
        case TA_NATIVE_STATIC_MATH_POW: case TA_NATIVE_STATIC_MATH_IMUL: case TA_NATIVE_STATIC_MATH_CLZ32:
        case TA_NATIVE_STATIC_MATH_ROUND: case TA_NATIVE_STATIC_MATH_SIGN: case TA_NATIVE_STATIC_MATH_F16ROUND:
            return ta_invoke_math_exact(state, id, arg, second);
        case TA_NATIVE_GLOBAL_ESCAPE: return ta_invoke_escape(state, TA_LEGACY_ESCAPE, arg);
        case TA_NATIVE_GLOBAL_UNESCAPE: return ta_invoke_escape(state, TA_LEGACY_UNESCAPE, arg);
        case TA_NATIVE_GLOBAL_ENCODEURI: return ta_invoke_escape(state, TA_URI_ENCODE, arg);
        case TA_NATIVE_GLOBAL_ENCODEURICOMPONENT: return ta_invoke_escape(state, TA_URI_ENCODE_COMPONENT, arg);
        case TA_NATIVE_GLOBAL_DECODEURI: return ta_invoke_escape(state, TA_URI_DECODE, arg);
        case TA_NATIVE_GLOBAL_DECODEURICOMPONENT: return ta_invoke_escape(state, TA_URI_DECODE_COMPONENT, arg);
    }
    if (id == TA_NATIVE_PROPERTYISENUMERABLE || id == TA_NATIVE_HASOWNPROPERTY || id == TA_NATIVE_STATIC_OBJECT_HASOWN) {
        ta_property_query query = id == TA_NATIVE_STATIC_OBJECT_HASOWN ? (ta_property_query){arg, second} : (ta_property_query){receiver, arg};
        return ta_own_test(state, id, query) && ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state)));
    }
    if (id == TA_NATIVE_STATIC_OBJECT_IS) return ta_same_value(state, arg, second);
    switch (id) {
        case TA_NATIVE_STATIC_NUMBER_ISFINITE:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISFINITE)));
        case TA_NATIVE_STATIC_NUMBER_ISNAN:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISNAN)));
        case TA_NATIVE_STATIC_NUMBER_ISINTEGER:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISINTEGER)));
        case TA_NATIVE_STATIC_NUMBER_ISSAFEINTEGER:
            return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_number_predicate(arg, TA_NUMBER_ISSAFEINTEGER)));
    }
    if (id == TA_NATIVE_GLOBAL_ISFINITE || id == TA_NATIVE_GLOBAL_ISNAN ||
        id == TA_NATIVE_GLOBAL_PARSEFLOAT || id == TA_NATIVE_GLOBAL_PARSEINT)
        return ta_numeric_global(state, id, arg, second);
    if (id == TA_NATIVE_PROTO_ITERATOR_ITERATOR) return ta_push_slot(state, receiver);
    if (id == TA_NATIVE_PROTO_STRING_ITERATOR || id == TA_NATIVE_PROTO_MAP_ENTRIES || id == TA_NATIVE_PROTO_SET_ENTRIES ||
        id == TA_NATIVE_PROTO_MAP_KEYS || id == TA_NATIVE_PROTO_MAP_VALUES || id == TA_NATIVE_PROTO_SET_VALUES) {
        uint8_t owner = ta_native_methods[id].owner, kind = ta_tag_kind(receiver.bits);
        if (owner == TA_STRING) {
            if (kind == TA_NULL || kind == TA_VOID)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "String iterator requires a receiver");
            if (!ta_value_string(state, receiver)) return false;
            receiver = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (owner != kind) return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection iterator receiver");
        unsigned mode = owner == TA_STRING ? TA_ITER_DEFAULT : id == TA_NATIVE_PROTO_MAP_KEYS ? TA_ITER_KEYS :
            id == TA_NATIVE_PROTO_SET_ENTRIES || id == TA_NATIVE_PROTO_MAP_ENTRIES ? TA_ITER_ENTRIES : TA_ITER_VALUES;
        if (!ta_push_slot(state, receiver) || !ta_push(state, mode) || !ta_iterator_make(state)) return false;
        return ta_push_slot(state, ta_pack_value(TA_ITERATOR, ta_pop(state)));
    }
    if (ta_native_methods[id].owner == TA_ITERATOR) {
        const ta_object *object = ta_tag_kind(receiver.bits) == TA_ITERATOR ?
            ta_iterator_object(state, ta_unpack_scalar(receiver)) : NULL;
        if (!object || ta_iterator_next_id(object->value.iterator) != id)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator next called with incompatible receiver");
        if (!ta_push(state, ta_unpack_scalar(receiver)) || !ta_iter_instruction(state, TA_INTRINSIC_ITER_NEXT)) return false;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
    }
    if (ta_native_methods[id].owner == TA_ARRAY) {
        if (id == TA_NATIVE_ARRAY_WITH || id == TA_NATIVE_ARRAY_AT || id == TA_NATIVE_ARRAY_TO_REVERSED)
            return ta_array_copy_or_at(state, id, receiver, args);
        if (id == TA_NATIVE_ARRAY_KEYS) return ta_generic_array_iterator(state, receiver, TA_ITER_KEYS);
        if (id == TA_NATIVE_ARRAY_VALUES) return ta_generic_array_iterator(state, receiver, TA_ITER_VALUES);
        if (id == TA_NATIVE_ARRAY_ENTRIES) return ta_generic_array_iterator(state, receiver, TA_ITER_ENTRIES);
        if (id == TA_NATIVE_ARRAY_APPEND || id == TA_NATIVE_ARRAY_POP) return ta_array_mutate(state, id, receiver, args);
        return ta_array_search(state, id, receiver, args);
    }
    if (ta_native_methods[id].owner == TA_BIGINT) return ta_bigint_method(state, id, receiver, arg);
    if (ta_native_methods[id].owner == TA_NUMBER) return ta_number_method(state, id, receiver, arg);
    if (id == TA_NATIVE_PROTO_STRING_SEARCH || id == TA_NATIVE_PROTO_REGEXP_SEARCH || id == TA_NATIVE_PROTO_REGEXP_TEST)
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED); /* Image lacks the compiled protocol. */
    if (ta_native_methods[id].owner == TA_STRING) return ta_invoke_text_method(state, id, receiver, arg, second);
    if (ta_native_methods[id].intrinsic) return ta_invoke_collection_method(state, id, receiver, arg, second);
    switch (id) {
        case TA_NATIVE_TOSTRING: return ta_borrowed_tag(state, receiver);
        case TA_NATIVE_ISPROTOTYPEOF: return ta_prototype_test(state, receiver, arg);
        case TA_NATIVE_VALUEOF: {
            uint8_t kind = ta_tag_kind(receiver.bits);
            if (ta_object_type(kind)) return ta_push_slot(state, receiver);
            if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid valueOf receiver");
            return ta_box_object(state, receiver, TA_BOX_TO_OBJECT);
        }
        case TA_NATIVE_ERROR_TOSTRING:
            if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_value_string(state, ta_pack_value(TA_ERROR_TEXT, record->identity))) return false;
            return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* Borrow the validated import operand window through the call. Helpers can
 * use the stack above it; every supplied value stays rooted. Legacy native
 * imports carry one or two arguments and have no explicit count lane. */
static bool ta_invoke_native_constructor(ta_tinyscript_invocation *, ta_binary64, ta_binary64, ta_native_arguments);

static bool ta_call_native(ta_tinyscript_invocation *state, uint32_t width, bool counted, bool construct, bool has_receiver)
{
    uint32_t count = counted ? (uint32_t)(int32_t)ta_pop(state) : width;
    if (count > width) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t base = state->value_count - width - 2;
    ta_binary64 *frame = state->values + base;
    ta_binary64 receiver = has_receiver ? state->values[--base] : ta_pack_value(TA_VOID, 0);
    /* Forward native call/apply in their operand window. Only the eventual
     * guest target gets a WASM frame, preserving ordinary effects and throws. */
    unsigned forwards = 0;
    bool truth_result = false;
    for (;;) {
        const ta_bound_function *bound = ta_bound_at(state, frame[1]);
        if (bound) {
            if (bound->count > width - count) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            for (uint32_t i = count; i; --i) frame[1 + bound->count + i] = frame[1 + i];
            for (uint32_t i = 0; i < bound->count; ++i) frame[2 + i] = bound->arguments[i];
            count += bound->count;
            if (!construct) frame[0] = bound->receiver;
            else if (frame[0].bits == frame[1].bits) frame[0] = bound->target;
            frame[1] = bound->target;
            continue;
        }
        if (construct || ta_tag_kind(frame[1].bits) != TA_NATIVE) break;
        uint32_t method = (uint32_t)frame[1].bits;
        if (method == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE && (bound = ta_bound_at(state, frame[0])) != NULL) {
            /* OrdinaryHasInstance on a bound function invokes its target's
             * full instanceof protocol, including an overridden guest hook. */
            if (++forwards > TA_FRAME_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            frame[0] = bound->target;
            if (!ta_push_slot(state, frame[0]) || !ta_instance_method(state)) return false;
            ta_binary64 hook = state->values[--state->value_count];
            if (ta_tag_kind(hook.bits) == TA_VOID) break;
            if (!ta_callable(hook)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Instance hook must be callable");
            if (!width) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (!count) frame[2] = ta_pack_value(TA_VOID, 0);
            frame[1] = hook;
            count = 1;
            truth_result = true;
            continue;
        }
        if (method != TA_NATIVE_PROTO_FUNCTION_CALL && method != TA_NATIVE_PROTO_FUNCTION_APPLY) break;
        if (++forwards > TA_FRAME_DEPTH) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_binary64 target = frame[0], undef = ta_pack_value(TA_VOID, 0);
        if (!ta_callable(target)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Function receiver is not callable");
        frame[0] = count ? frame[2] : undef;
        frame[1] = target;
        if (method == TA_NATIVE_PROTO_FUNCTION_CALL) {
            if (count) --count;
            for (uint32_t i = 0; i < count; ++i) frame[2 + i] = frame[3 + i];
        } else {
            ta_binary64 list = count > 1 ? frame[3] : undef;
            uint8_t kind = ta_tag_kind(list.bits);
            uint64_t length = 0;
            if (kind != TA_NULL && kind != TA_VOID) {
                if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Argument list must be an object");
                if (!ta_array_like_length(state, list, &length)) return false;
                if (length > width) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            }
            count = (uint32_t)length;
            for (uint32_t i = 0; i < count; ++i)
                if (!ta_array_like_index(state, list, i, &frame[2 + i].bits)) return false;
        }
    }
    if (ta_tag_kind(frame[1].bits) == TA_FUNCTION) {
        ta_binary64 target = frame[1];
        uint32_t slot = ta_function_target(state, ta_unpack_scalar(target));
        if (!slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
        if (fn->type->count != width + 4u) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        ta_binary64 new_target = construct ? frame[0] : ta_pack_value(TA_VOID, 0);
        if (construct && !has_receiver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        state->values[base] = construct ? receiver : frame[0];
        for (uint32_t i = 0; i < width; ++i) state->values[base + 1 + i] = i < count ? frame[2 + i] : ta_pack_value(TA_VOID, 0);
        state->value_count = base + width + 1;
        if (!ta_push_slot(state, target) || !ta_push_slot(state, new_target) || !ta_push(state, count) || !ta_start_frame(state, fn))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->frames[state->frame_count - 1].truth_result = truth_result;
        return true;
    }
    unsigned id = (uint32_t)frame[1].bits;
    if (!construct && ta_tag_kind(frame[1].bits) == TA_NATIVE && id < TA_NATIVE_COUNT && ta_visitor_modes[id]) {
        if (!state->module->array_visitor) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        ta_binary64 list = frame[0], undef = ta_pack_value(TA_VOID, 0);
        if (ta_tag_kind(list.bits) == TA_NULL || ta_tag_kind(list.bits) == TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
        if (!ta_object_type(ta_tag_kind(list.bits))) {
            if (!ta_box_object(state, list, TA_BOX_TO_OBJECT)) return false;
            list = state->values[--state->value_count];
        }
        ta_binary64 callback = count ? frame[2] : undef, option = count > 1 ? frame[3] : undef;
        state->value_count = base;
        if (!ta_push_slot(state, list) || !ta_push_slot(state, callback) || !ta_push_slot(state, option) ||
            !ta_push(state, count > 1) || !ta_push(state, ta_visitor_modes[id]) ||
            !ta_start_frame(state, &state->module->functions[state->module->array_visitor - 1]))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->frames[state->frame_count - 1].truth_result = truth_result;
        return true;
    }
    ta_native_arguments args = {frame + 2, count};
    ta_accessor_call access = {0};
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_ASSIGN) {
        if (!count || ta_tag_kind(args.values[0].bits) == TA_VOID || ta_tag_kind(args.values[0].bits) == TA_NULL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign properties to null or undefined");
        if (!ta_box_object(state, args.values[0], TA_BOX_TO_OBJECT)) return false;
        ta_binary64 target = state->values[--state->value_count];
        ta_binary64 result = truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target;
        if (count == 1) { state->value_count = base; return ta_push_slot(state, result); }
        if (!ta_array_from_arguments(state, args, false)) return false;
        ta_binary64 list = state->values[--state->value_count];
        uint32_t handle = (uint32_t)list.bits;
        ta_array_at(state, handle)->elements.values[0] = target.bits;
        state->value_count = base;
        return ta_push_slot(state, result) && ta_start_own_driver(state, list, handle, handle, TA_VISIT_ASSIGN_SOURCES);
    }
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTIES) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = count ? args.values[0] : undef;
        ta_binary64 descriptors = count > 1 ? args.values[1] : undef;
        state->value_count = base;
        return ta_begin_definitions(state, target, descriptors, truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target);
    }
    if (!construct && id == TA_NATIVE_STATIC_OBJECT_CREATE && count >= 2 && ta_tag_kind(args.values[1].bits) != TA_VOID) {
        ta_binary64 parent = args.values[0], descriptors = args.values[1];
        state->value_count = base;
        if (!ta_push_slot(state, parent) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
            !ta_record_operation(state, TA_INTRINSIC_OBJECT_CREATE)) return false;
        ta_binary64 target = ta_pack_value(TA_RECORD, ta_pop(state));
        return ta_begin_definitions(state, target, descriptors, truth_result ? ta_pack_value(TA_BOOLEAN, 1) : target);
    }
    if (!construct && count && (id == TA_NATIVE_STATIC_OBJECT_VALUES || id == TA_NATIVE_STATIC_OBJECT_ENTRIES) &&
        ta_needs_own_visits(state, args.values[0])) {
        ta_binary64 source = args.values[0];
        state->value_count = base;
        return ta_begin_values(state, source, ta_static_intrinsics[id], true, truth_result);
    }
    if (!construct && state->has_guest_accessors && state->module->definition_driver &&
        (id == TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY || id == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY)) {
        ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = count ? args.values[0] : undef;
        ta_binary64 desc = count > 2 ? args.values[2] : undef;
        if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
        ta_key key;
        if (!ta_property_key(state, count > 1 ? args.values[1] : undef, &key)) return false;
        if (!ta_object_type(ta_tag_kind(desc.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Property descriptor must be an object");
        state->value_count = base;
        if (!ta_push_slot(state, target) || !ta_push_slot(state, ta_pack_value(key.type, key.value)) ||
            !ta_push_slot(state, desc) || !ta_push(state, id == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY) ||
            !ta_start_frame(state, &state->module->functions[state->module->definition_driver - 1]))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->frames[state->frame_count - 1].truth_result = truth_result;
        return true;
    }
    bool ok = !construct && (id == TA_NATIVE_STATIC_REFLECT_GET || id == TA_NATIVE_STATIC_REFLECT_SET) ?
                  ta_reflect_property(state, id, args, &access) :
              construct ? ta_invoke_native_constructor(state, frame[0], frame[1], args) :
                          ta_invoke_native(state, frame[0], frame[1], args);
    ta_binary64 result = ok ? state->values[state->value_count - 1] : ta_pack_value(TA_VOID, 0);
    bool aggregate = id == TA_NATIVE_GLOBAL_AGGREGATEERROR;
    ta_binary64 absent = ta_pack_value(TA_VOID, 0), deferred = absent;
    ta_binary64 iterable = aggregate && count ? frame[2] : absent;
    unsigned options_index = aggregate ? 2 : 1;
    ta_binary64 options = count > options_index ? args.values[options_index] : absent;
    state->value_count = base;
    if (!ok) {
        if (state->status == TA_TINYSCRIPT_EFFECT) state->effect_truth_result = truth_result;
        return false;
    }
    if (ta_constructors[ta_constructor_slots[id]].error && id != TA_NATIVE_GLOBAL_SUPPRESSEDERROR &&
        !ta_error_cause(state, ta_record_at(state, ta_unpack_scalar(result)), options, &deferred)) return false;
    if (aggregate || deferred.bits != absent.bits) {
        if (!state->module->iterable_driver) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        double list = 0;
        if (aggregate) {
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            list = ta_pop(state);
            if (!ta_hidden_field(state, ta_record_at(state, ta_unpack_scalar(result)), ta_fixed_key(TA_FIELD_ERRORS),
                                 ta_pack_value(TA_ARRAY, list))) return false;
        }
        if (!ta_push_slot(state, iterable) || !ta_push_slot(state, result) || !ta_push_slot(state, deferred) || !ta_push(state, list) ||
            !ta_start_frame(state, &state->module->functions[state->module->iterable_driver - 1]))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        state->frames[state->frame_count - 1].truth_result = truth_result;
        return true;
    }
    if (access.target.bits) {
        if (!ta_enter_accessor(state, &access)) return false;
        state->frames[state->frame_count - 1].truth_result = truth_result;
        return true;
    }
    if (!ta_push_slot(state, result)) return false;
    if (!truth_result) return true;
    return ta_boolean_result(state);
}

static ta_record *ta_record_storage(ta_tinyscript_invocation *state, ta_record *proto)
{
    ta_record *obj = ta_allocate(&state->managed, sizeof *obj, _Alignof(ta_record));
    if (!obj) { ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); return NULL; }
    obj->prototype = ta_record_ref(proto);
    obj->string_indices = false;
    obj->nonextensible = obj->has_own_accessors = false;
    return obj;
}

static bool ta_new_record(ta_tinyscript_invocation *state, ta_record *proto, const ta_map_pair *first)
{
    ta_record *obj = ta_record_storage(state, proto);
    if (!obj) return false;
    obj->field_count = first != NULL;
    if (first) obj->fields[0] = *first;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = obj});
}

static bool ta_new_boxed_record(ta_tinyscript_invocation *state, ta_record *proto, ta_binary64 primitive)
{
    bool string = ta_tag_kind(primitive.bits) == TA_STRING;
    ta_boxed_record *box = ta_allocate(&state->managed, string ? sizeof(ta_string_box) : sizeof *box, _Alignof(ta_boxed_record));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_boxed_record){.ordinary.prototype = ta_record_ref(proto), .primitive = primitive};
    if (string) {
        ta_string_box *wrapper = (ta_string_box *)box;
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(primitive), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        wrapper->units = text.units;
        if (text.units.data == text.single) {
            ta_copy(wrapper->immediate, text.single, text.units.length);
            wrapper->units.data = wrapper->immediate;
        }
        box->ordinary.string_indices = true;
        ta_map_pair length = {.key = ta_fixed_key(TA_FIELD_LENGTH), .value = ta_pack_value(TA_NUMBER, (double)(text.units.length / 2)).bits};
        length.key.read_only = true;
        state->has_read_only_fields = true;
        length.key.permanent = true;
        length.key.hidden = true;
        if (!ta_record_put(&box->ordinary, &length, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
        .value.ordinary = {.record = &box->ordinary, .boxed = true}});
}

static bool ta_ensure_root(ta_tinyscript_invocation *state)
{
    if (state->root) return true;
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *root = ta_record_at(state, ta_pop(state));
    ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_OBJECT).bits};
    constructor.key.hidden = true;
    if (!ta_record_put(root, &constructor, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_map_pair accessor = {.key = {.type = TA_STRING, .value = TA_PROTO_NAME_REFERENCE, .tail = {ta_proto_name, sizeof ta_proto_name}, .hidden = true},
        .value = ta_tag_prefix(0)};
    if (!ta_record_put(root, &accessor, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned id = 1; id <= TA_NATIVE_PROPERTYISENUMERABLE; ++id) {
        ta_map_pair method = {.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id).bits};
        method.key.hidden = true;
        if (!ta_record_put(root, &method, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    state->root = root;
    return true;
}

static bool ta_hidden_field(ta_tinyscript_invocation *state, ta_record *record, ta_key key, ta_binary64 value)
{
    key.hidden = true;
    if (key.read_only) state->has_read_only_fields = true;
    ta_map_pair pair = {.key = key, .value = value.bits};
    return ta_record_put(record, &pair, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Species prototypes are shared across iterators. Only guest-visible iterator
 * objects need a property record. Internal traversal needs just the cursor. */
static unsigned ta_iterator_family(const ta_iterator *it)
{
    if (it->array_like || it->source == TA_ARRAY) return 0;
    if (it->source == TA_MAP) return 1;
    if (it->source == TA_SET) return 2;
    return 3;
}

static bool ta_iterator_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver)
{
    const ta_object *object = ta_iterator_object(state, ta_unpack_scalar(*receiver));
    if (!object) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_iterator *it = object->value.iterator;
    if (!it->properties) {
        if (!state->iterator_base) {
            if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
            ta_record *base = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, base, ta_protocol_key(TA_WELL_KNOWN_ITERATOR),
                                 ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ITERATOR_ITERATOR))) return false;
            state->iterator_base = base->identity;
        }
        unsigned family = ta_iterator_family(it);
        if (!state->iterator_species[family]) {
            static const char *const labels[] = {"Array Iterator", "Map Iterator", "Set Iterator", "String Iterator"};
            if (!ta_new_record(state, ta_record_at(state, state->iterator_base), NULL)) return false;
            ta_record *species = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, species, ta_fixed_key(TA_FIELD_NEXT),
                                 ta_pack_value(TA_NATIVE, ta_iterator_next_id(it))) ||
                !ta_ascii_value(state, ta_text(labels[family]))) return false;
            ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
            tag.read_only = true;
            if (!ta_hidden_field(state, species, tag, state->values[--state->value_count])) return false;
            state->iterator_species[family] = species->identity;
        }
        if (!ta_new_record(state, ta_record_at(state, state->iterator_species[family]), NULL)) return false;
        it->properties = (uint32_t)ta_pop(state);
    }
    *receiver = ta_pack_value(TA_RECORD, it->properties);
    return true;
}

static bool ta_get_primitive_prototype(ta_tinyscript_invocation *state, uint8_t owner)
{
    uint32_t *handle = owner == TA_SYMBOL ? &state->symbol_prototype : owner == TA_BOOLEAN ? &state->boolean_prototype : owner == TA_STRING ? &state->string_prototype :
        owner == TA_BIGINT ? &state->bigint_prototype : &state->number_prototype;
    if (*handle) return ta_push(state, *handle);
    if (!ta_ensure_root(state)) return false;
    if (owner == TA_BOOLEAN || owner == TA_NUMBER || owner == TA_STRING) {
        if (!ta_new_boxed_record(state, state->root, ta_pack_value(owner, owner == TA_STRING ? INT32_MIN : 0))) return false;
    } else if (!ta_new_record(state, state->root, NULL)) return false;
    ta_record *proto = ta_record_at(state, ta_pop(state));
    for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot) {
        if (ta_constructors[slot].kind == owner &&
            !ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_CONSTRUCTOR), ta_pack_value(TA_NATIVE, ta_constructors[slot].id))) return false;
    }
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (id == TA_NATIVE_PROTO_STRING_ITERATOR && owner == TA_STRING) {
            if (!ta_hidden_field(state, proto, ta_protocol_key(TA_WELL_KNOWN_ITERATOR), ta_pack_value(TA_NATIVE, id))) return false;
            continue;
        }
        if (id != TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE && ta_native_methods[id].owner == owner &&
            !ta_hidden_field(state, proto, ta_native_key(id), ta_pack_value(TA_NATIVE, id))) return false;
    }
    if (owner == TA_SYMBOL) {
        ta_key key;
        if (!ta_ascii_value(state, ta_text("description")) ||
            !ta_property_key(state, state->values[--state->value_count], &key)) return false;
        ta_accessor_descriptor getter = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_SYMBOL_DESCRIPTION), ta_pack_value(TA_VOID, 0)};
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = getter}) ||
            !ta_hidden_field(state, proto, key, ta_pack_value(TA_ACCESSOR, ta_pop(state)))) return false;
        key = ta_protocol_key(TA_WELL_KNOWN_TOPRIMITIVE);
        key.read_only = true;
        if (!ta_hidden_field(state, proto, key, ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_SYMBOL_TOPRIMITIVE))) return false;
    }
    if (owner == TA_BIGINT || owner == TA_SYMBOL) {
        if (!ta_ascii_value(state, ta_text(owner == TA_SYMBOL ? "Symbol" : "BigInt"))) return false;
        ta_binary64 name = state->values[--state->value_count];
        ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
        tag.read_only = true;
        if (!ta_hidden_field(state, proto, tag, name)) return false;
    }
    *handle = proto->identity;
    return ta_push(state, proto->identity);
}

static bool ta_function_header(ta_tinyscript_invocation *state, ta_record *record, ta_binary64 length, ta_binary64 name)
{
    ta_key size = ta_fixed_key(TA_FIELD_LENGTH), label = ta_fixed_key(TA_FIELD_NAME);
    size.read_only = label.read_only = true;
    return ta_hidden_field(state, record, size, length) && ta_hidden_field(state, record, label, name);
}

static bool ta_make_bound(ta_tinyscript_invocation *state, ta_binary64 target, ta_native_arguments args)
{
    if (!ta_callable(target)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Bind requires a callable");
    ta_binary64 backing = target;
    if (!ta_function_properties(state, &backing)) return false;
    const ta_record *source = ta_record_at(state, ta_unpack_scalar(backing));
    ta_binary64 value;
    uint32_t count = args.count ? args.count - 1 : 0;
    ta_key size = ta_fixed_key(TA_FIELD_LENGTH), name = ta_fixed_key(TA_FIELD_NAME);
    double length = 0;
    if (ta_record_own(source, &size, &value.bits) && ta_tag_kind(value.bits) == TA_NUMBER && value.number > count)
        length = ta_round_integral(TA_OP_F64_TRUNC, value.number) - count;
    uint32_t first = state->value_count;
    if (!ta_ascii_value(state, ta_text("bound "))) return false;
    state->values[first].number = ta_unpack_scalar(state->values[first]);
    if (ta_chain_lookup(state, target, &name, &value.bits, NULL) && ta_tag_kind(value.bits) == TA_STRING &&
        !ta_push(state, ta_unpack_scalar(value))) return false;
    if (!ta_join_text_parts(state, first)) return false;
    ta_binary64 label = state->values[--state->value_count];
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *record = ta_record_at(state, ta_pop(state));
    record->prototype = ta_parent_ref(state, target);
    if (!ta_function_header(state, record, ta_pack_value(TA_NUMBER, length), label)) return false;
    ta_bound_function *f = ta_allocate(&state->managed, sizeof *f + count * sizeof *f->arguments, _Alignof(ta_bound_function));
    if (!f) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *f = (ta_bound_function){target, args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), record->identity, count};
    for (uint32_t i = 0; i < count; ++i) f->arguments[i] = args.values[i + 1];
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_BOUND_FUNCTION, .value.bound = f})) return false;
    return ta_push_slot(state, ta_pack_value(TA_FUNCTION, ta_pop(state)));
}

static bool ta_ensure_function_prototype(ta_tinyscript_invocation *state)
{
    if (state->function_prototype) return true;
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *r = ta_record_at(state, ta_pop(state));
    ta_key fixed = ta_protocol_key(TA_WELL_KNOWN_HASINSTANCE);
    fixed.read_only = fixed.permanent = true;
    if (!ta_function_header(state, r, ta_pack_value(TA_NUMBER, 0), ta_pack_value(TA_STRING, (double)INT32_MIN)) ||
        !ta_hidden_field(state, r, ta_fixed_key(TA_FIELD_CONSTRUCTOR), ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_FUNCTION)) ||
        !ta_hidden_field(state, r, fixed, ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_HASINSTANCE))) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id) {
        if (ta_native_methods[id].owner != TA_FUNCTION || id == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE ||
            id == TA_NATIVE_PROTO_FUNCTION_HASINSTANCE) continue;
        if (!ta_hidden_field(state, r, ta_native_key(id), ta_pack_value(TA_NATIVE, id))) return false;
    }
    state->function_prototype = r->identity;
    return true;
}

static ta_record *ta_cached_function_record(const ta_tinyscript_invocation *state, ta_binary64 function)
{
    double ref = ta_unpack_scalar(function);
    if (ta_tag_kind(function.bits) == TA_NATIVE) {
        uint32_t native = (uint32_t)function.bits;
        if (native == TA_NATIVE_PROTO_FUNCTION_PROTOTYPE) return ta_record_at(state, state->function_prototype);
        if (native >= TA_NATIVE_COUNT) return NULL;
        unsigned slot = ta_constructor_slots[native];
        if (slot) return ta_record_at(state, state->constructor_properties[slot]);
        ref = -ref; /* Native IDs and positive guest slots share a registry. */
    } else if (ref < 0) {
        const ta_bound_function *bound = ta_bound_at(state, function);
        if (bound) return ta_record_at(state, bound->properties);
        const ta_closure *closure = ta_closure_at(state, ref);
        return closure ? ta_record_at(state, closure->properties) : NULL;
    }
    if (!state->function_registry) return NULL;
    ta_key key = ta_index_key(ref);
    uint64_t word;
    if (!ta_record_own(ta_record_at(state, state->function_registry), &key, &word)) return NULL;
    return ta_record_at(state, (uint32_t)word);
}

static ta_record *ta_get_function_registry(ta_tinyscript_invocation *state)
{
    if (!state->function_registry) {
        if (!ta_new_record(state, NULL, NULL)) return NULL;
        state->function_registry = (uint32_t)ta_pop(state);
    }
    return ta_record_at(state, state->function_registry);
}

/* Ordinary closures have no spare cell. Only a source method containing a
 * lexical super property reserves one, filled once at its definition site. */
static bool ta_install_home(ta_tinyscript_invocation *state, ta_binary64 method, ta_binary64 home)
{
    if (ta_tag_kind(method.bits) != TA_FUNCTION || ta_unpack_scalar(method) >= 0) return true;
    ta_closure *closure = ta_closure_at(state, ta_unpack_scalar(method));
    if (!closure || !closure->count) return true;
    ta_object *last = ta_cell_at(state, closure->cells[closure->count - 1]);
    if (!last) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (last->value.cell == TA_UNBOUND_HOME) last->value.cell = home.bits;
    return true;
}

/* Positive references are stable image table slots shared across calls in a
 * realm. A closure holds its own property record, so two evaluations of the
 * same source function never share writes or constructor prototypes. */
static bool ta_guest_function_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver)
{
    double ref = ta_unpack_scalar(*receiver);
    uint32_t slot = ta_function_target(state, ref);
    if (!slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t target = state->module->tables[0].slots[slot];
    const ta_prepared_function *function = &state->module->functions[target - 1];
    if (!function->callable_kind) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_closure *closure = ref < 0 ? ta_closure_at(state, ref) : NULL;
    if (!ta_new_record(state, state->root, NULL)) return false;
    ta_record *record = ta_record_at(state, ta_pop(state));
    record->prototype = ta_function_proto_ref();
    if (!ta_function_header(state, record, ta_pack_value(TA_NUMBER, function->source_arity), ta_pack_value(TA_STRING, function->name_offset)))
        return false;
    if (function->callable_kind >= TA_JS_CONSTRUCTOR) {
        ta_map_pair constructor = {.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = receiver->bits};
        constructor.key.hidden = true;
        if (!ta_new_record(state, state->root, &constructor)) return false;
        ta_binary64 prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        if (function->callable_kind >= TA_JS_CLASS && !ta_install_home(state, *receiver, prototype)) return false;
        if (!ta_hidden_field(state, record, ta_fixed_attributes(TA_FIELD_PROTOTYPE, function->callable_kind < TA_JS_CLASS, false), prototype)) return false;
    }
    ta_binary64 backing = ta_pack_value(TA_RECORD, record->identity);
    if (closure) closure->properties = record->identity;
    else {
        ta_record *registry = ta_get_function_registry(state);
        if (!registry || !ta_record_put(registry, &(ta_map_pair){.key = ta_index_key(slot), .value = backing.bits}, &state->managed))
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    *receiver = backing;
    return true;
}

static bool ta_init_constructor(ta_tinyscript_invocation *state, unsigned slot)
{
    if (!state->constructor_properties[slot]) {
        unsigned native = ta_constructors[slot].id;
        unsigned error = ta_constructors[slot].error;
        unsigned kind = ta_constructors[slot].kind;
        ta_binary64 prototype;
        if (error) {
            if (!ta_ensure_error_prototype(state, error)) return false;
            prototype = ta_pack_value(TA_RECORD, state->error_prototypes[error]);
        } else if (kind == TA_FUNCTION) prototype = ta_function_proto_ref();
        else if (kind == TA_ARRAY) {
            if (!ta_array_prototype(state)) return false;
            prototype = ta_pack_value(TA_ARRAY, ta_pop(state));
        } else if (kind == TA_RECORD) {
            if (!ta_ensure_root(state)) return false;
            prototype = ta_record_ref(state->root);
        } else {
            if (!ta_get_primitive_prototype(state, (uint8_t)kind)) return false;
            prototype = ta_pack_value(TA_RECORD, ta_pop(state));
        }
        if (!ta_new_record(state, state->root, NULL)) return false;
        ta_record *record = ta_record_at(state, ta_pop(state));
        record->prototype = error > TA_ERROR_ERROR ? ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ERROR) : ta_function_proto_ref();
        ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
        key.read_only = true;
        key.permanent = true;
        if (!ta_function_header(state, record, ta_pack_value(TA_NUMBER, ta_native_methods[native].arity),
                                ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native)) ||
            !ta_hidden_field(state, record, key, prototype)) return false;
        for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
            if (!ta_equal(ta_text(ta_static_functions[i].owner), ta_text(ta_native_methods[native].name))) continue;
            uint32_t id = ta_static_functions[i].id;
            if (!ta_hidden_field(state, record, ta_native_key(id), ta_pack_value(TA_NATIVE, id))) return false;
        }
        if (kind == TA_ARRAY) {
            ta_accessor_descriptor getter = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES), ta_pack_value(TA_VOID, 0)};
            key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            key.read_only = true;
            if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = getter}) ||
                !ta_hidden_field(state, record, key, ta_pack_value(TA_ACCESSOR, ta_pop(state)))) return false;
        }
        if (kind == TA_SYMBOL) {
            for (int id = 1; id < TA_SYMBOL_COUNT; ++id) {
                ta_binary64 member = ta_pack_value(TA_STRING, TA_SYMBOL_MEMBER_REFERENCE + id);
                if (!ta_property_key(state, member, &key)) return false;
                key.read_only = key.permanent = true;
                if (!ta_hidden_field(state, record, key, ta_pack_value(TA_SYMBOL, -id))) return false;
            }
        }
        if (kind == TA_NUMBER) {
            for (size_t i = 0; i < sizeof ta_number_constants / sizeof ta_number_constants[0]; ++i) {
                if (!ta_ascii_value(state, ta_text(ta_number_constants[i].name))) return false;
                ta_binary64 name = state->values[--state->value_count];
                if (!ta_property_key(state, name, &key)) return false;
                key.read_only = true;
                key.permanent = true;
                if (!ta_hidden_field(state, record, key, (ta_binary64){.bits = ta_number_constants[i].bits})) return false;
            }
        }
        state->constructor_properties[slot] = record->identity;
    }
    return true;
}

static bool ta_function_properties(ta_tinyscript_invocation *state, ta_binary64 *receiver)
{
    if (ta_tag_kind(receiver->bits) == TA_ITERATOR) return ta_iterator_properties(state, receiver);
    if (!ta_callable(*receiver)) return true;
    if (!ta_ensure_function_prototype(state)) return false;
    const ta_record *cached = ta_cached_function_record(state, *receiver);
    if (cached) { *receiver = ta_record_ref(cached); return true; }
    if (ta_tag_kind(receiver->bits) == TA_FUNCTION) return ta_guest_function_properties(state, receiver);
    if (ta_tag_kind(receiver->bits) != TA_NATIVE) return true;
    unsigned native = (unsigned)(uint32_t)receiver->bits;
    if (native >= TA_NATIVE_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    unsigned slot = ta_constructor_slots[native];
    if (!slot) {
        ta_record *registry = ta_get_function_registry(state);
        if (!registry || !ta_new_record(state, state->root, NULL)) return false;
        ta_record *r = ta_record_at(state, ta_pop(state));
        r->prototype = ta_function_proto_ref();
        ta_binary64 name = ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)native);
        if (!ta_function_header(state, r, ta_pack_value(TA_NUMBER, ta_native_methods[native].arity), name)) return false;
        *receiver = ta_record_ref(r);
        return ta_record_put(registry, &(ta_map_pair){.key = ta_index_key(-(double)native), .value = receiver->bits}, &state->managed) ||
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (ta_constructors[slot].error > TA_ERROR_ERROR && !ta_init_constructor(state, TA_CTOR_ERROR)) return false;
    if (!ta_init_constructor(state, slot)) return false;
    *receiver = ta_pack_value(TA_RECORD, state->constructor_properties[slot]);
    return true;
}

/* These are ordinary hidden data properties. Their key spans and names are
 * shared by the runtime. Only the realm's property slots are mutable. */
static bool ta_get_math_object(ta_tinyscript_invocation *state)
{
    if (state->math_object) return ta_push(state, state->math_object);
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *math = ta_record_at(state, ta_pop(state));
    for (unsigned i = 0; i < sizeof ta_math_constants / sizeof ta_math_constants[0]; ++i) {
        ta_key key = {.type = TA_STRING, .value = TA_MATH_NAME_REFERENCE + (int32_t)i, .read_only = true, .permanent = true};
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_hidden_field(state, math, key, ta_pack_value(TA_NUMBER, ta_math_constants[i].value))) return false;
    }
    for (unsigned i = 0; i < sizeof ta_math_functions; ++i) {
        unsigned id = ta_math_functions[i];
        if (!ta_hidden_field(state, math, ta_native_key(id), ta_pack_value(TA_NATIVE, id))) return false;
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_hidden_field(state, math, tag, ta_pack_value(TA_STRING, TA_FIELD_MATH))) return false;
    state->math_object = math->identity;
    return ta_push(state, math->identity);
}

static bool ta_new_with_prototype(ta_tinyscript_invocation *state, ta_binary64 prototype)
{
    if (!ta_ensure_root(state)) return false;
    uint8_t kind = ta_tag_kind(prototype.bits);
    if (ta_object_type(kind) && kind != TA_RECORD && kind != TA_ARRAY && !ta_callable(prototype))
        return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_record *instance = ta_record_at(state, ta_pop(state));
    instance->prototype = ta_object_type(kind) ? prototype : ta_record_ref(state->root);
    return ta_push_slot(state, ta_record_ref(instance));
}

static bool ta_require_constructor(ta_tinyscript_invocation *state, ta_binary64 callee)
{
    const ta_bound_function *bound;
    while ((bound = ta_bound_at(state, callee)) != NULL) callee = bound->target;
    if (ta_tag_kind(callee.bits) == TA_NATIVE && (uint32_t)callee.bits < TA_NATIVE_COUNT &&
        ta_constructors[ta_constructor_slots[(uint32_t)callee.bits]].constructible) return true;
    if (ta_tag_kind(callee.bits) != TA_FUNCTION)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not a constructor");
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callee));
    if (!slot) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
    return fn->callable_kind >= TA_JS_CONSTRUCTOR ||
           ta_language_error(state, TA_ERROR_TYPEERROR, "Function is not a constructor");
}

static bool ta_constructor_prototype(ta_tinyscript_invocation *state, ta_binary64 new_target, ta_binary64 *prototype)
{
    if (!ta_function_properties(state, &new_target)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_PROTOTYPE);
    *prototype = ta_pack_value(TA_VOID, 0);
    ta_record_lookup(state, ta_record_at(state, ta_unpack_scalar(new_target)), &key, &prototype->bits);
    ta_binary64 backing = *prototype;
    return ta_function_properties(state, &backing);
}

static bool ta_construct_receiver(ta_tinyscript_invocation *state, ta_binary64 callee, ta_binary64 new_target)
{
    const ta_bound_function *bound;
    while ((bound = ta_bound_at(state, callee)) != NULL) {
        if (callee.bits == new_target.bits) new_target = bound->target;
        callee = bound->target;
    }
    if (!ta_require_constructor(state, callee) ||
        (callee.bits != new_target.bits && !ta_require_constructor(state, new_target))) return false;
    if (ta_tag_kind(callee.bits) == TA_NATIVE) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callee));
    if (state->module->functions[state->module->tables[0].slots[slot] - 1].callable_kind == TA_JS_DERIVED)
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_binary64 prototype;
    return ta_constructor_prototype(state, new_target, &prototype) && ta_new_with_prototype(state, prototype);
}

static bool ta_invoke_native_constructor(ta_tinyscript_invocation *state, ta_binary64 new_target, ta_binary64 method,
                                         ta_native_arguments args)
{
    if (!ta_require_constructor(state, method)) return false;
    bool alternate = method.bits != new_target.bits;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    uint32_t id = (uint32_t)method.bits;
    ta_binary64 prototype = ta_pack_value(TA_VOID, 0);
    if (id == TA_NATIVE_GLOBAL_ARRAY) {
        if (alternate && !ta_constructor_prototype(state, new_target, &prototype)) return false;
        if (!ta_array_from_arguments(state, args, true)) return false;
        if (ta_object_type(ta_tag_kind(prototype.bits))) {
            ta_array *array = ta_array_at(state, ta_unpack_scalar(state->values[state->value_count - 1]));
            array->prototype = prototype;
        }
        return true;
    }
    if (id == TA_NATIVE_GLOBAL_OBJECT) {
        if (!alternate) return ta_box_object(state, first, TA_BOX_TO_OBJECT);
        return ta_constructor_prototype(state, new_target, &prototype) && ta_new_with_prototype(state, prototype);
    }
    unsigned error = ta_constructors[ta_constructor_slots[id]].error;
    if (error) {
        if (alternate && !ta_constructor_prototype(state, new_target, &prototype)) return false;
        return ta_invoke_error(state, error, args, prototype);
    }
    uint32_t mode;
    switch (id) {
        case TA_NATIVE_GLOBAL_NUMBER:
            if (!args.count) first = ta_pack_value(TA_NUMBER, 0);
            mode = TA_BOX_NEW_NUMBER;
            break;
        case TA_NATIVE_GLOBAL_STRING:
            if (!args.count) first = ta_pack_value(TA_STRING, INT32_MIN);
            mode = TA_BOX_NEW_STRING;
            break;
        case TA_NATIVE_GLOBAL_BOOLEAN:
            mode = TA_BOX_NEW_BOOLEAN;
            break;
        default: return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    }
    if (!ta_box_object(state, first, mode)) return false;
    if (alternate) {
        if (!ta_constructor_prototype(state, new_target, &prototype)) return false;
        if (ta_object_type(ta_tag_kind(prototype.bits))) {
            ta_record *box = ta_record_at(state, ta_unpack_scalar(state->values[state->value_count - 1]));
            box->prototype = prototype;
        }
    }
    return true;
}

static bool ta_box_object(ta_tinyscript_invocation *state, ta_binary64 value, uint32_t mode)
{
    if (mode == TA_BOX_NEW_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "BigInt is not a constructor");
    if (mode == TA_BOX_NEW_BOOLEAN) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        value = ta_pack_value(TA_BOOLEAN, ta_pop(state));
    } else if (mode == TA_BOX_NEW_NUMBER) {
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        value = ta_pack_value(TA_NUMBER, ta_pop(state));
    } else if (mode == TA_BOX_NEW_STRING) {
        if (ta_tag_kind(value.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot box a Symbol as a String");
        if (!ta_value_string(state, value)) return false;
        value = ta_pack_value(TA_STRING, ta_pop(state));
    } else if (mode != TA_BOX_TO_OBJECT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t kind = ta_tag_kind(value.bits);
    if (ta_object_type(kind)) return ta_push_slot(state, value);
    if (kind == TA_VOID || kind == TA_NULL) {
        if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    } else {
        if (kind != TA_SYMBOL && kind != TA_BOOLEAN && kind != TA_NUMBER && kind != TA_BIGINT && kind != TA_STRING) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
        if (!ta_get_primitive_prototype(state, kind)) return false;
        ta_record *proto = ta_record_at(state, ta_pop(state));
        if (!ta_new_boxed_record(state, proto, value)) return false;
    }
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* Identifiers and globalThis properties share the realm's ordinary object.
 * Only materialize it when a program performs a global lookup. The private
 * realm handle remains stable even if guest code replaces globalThis. */
static bool ta_descriptor_field(ta_tinyscript_invocation *state, ta_record *record, int32_t name, ta_binary64 value)
{
    ta_map_pair field = {.key = ta_fixed_key(name), .value = value.bits};
    return ta_record_put(record, &field, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Read raw own storage. Inspecting an accessor returns its function identity
 * without calling it. Numeric and symbol keys have already been canonicalized. */
static bool ta_descriptor_for(ta_tinyscript_invocation *state, ta_binary64 receiver, const ta_key *key)
{
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_own_attributes_of(state, receiver, key, &flags);
    if (attributes == TA_PROPERTY_INVALID) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (attributes == TA_PROPERTY_ABSENT) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_binary64 value;
    if (ta_tag_kind(receiver.bits) == TA_RECORD) {
        if (!ta_record_own(ta_record_at(state, (uint32_t)receiver.bits), key, &value.bits))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else if (ta_tag_kind(receiver.bits) == TA_ARRAY) {
        if (!ta_array_own(ta_array_at(state, (uint32_t)receiver.bits), key, &value.bits))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else {
        if (!ta_push_slot(state, receiver) || !ta_push_slot(state, ta_pack_value(key->type, key->value)) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
        value = state->values[--state->value_count];
    }
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *record = ta_record_at(state, ta_pop(state));
    ta_accessor_descriptor accessor;
    if (ta_accessor_pair(state, value.bits, &accessor)) {
        if (!ta_descriptor_field(state, record, TA_FIELD_GET, accessor.get) ||
            !ta_descriptor_field(state, record, TA_FIELD_SET, accessor.set)) return false;
    } else if (!ta_descriptor_field(state, record, TA_FIELD_VALUE, value) ||
               !ta_descriptor_field(state, record, TA_FIELD_WRITABLE, ta_pack_value(TA_BOOLEAN, !flags.read_only))) return false;
    return ta_descriptor_field(state, record, TA_FIELD_ENUMERABLE, ta_pack_value(TA_BOOLEAN, attributes == TA_PROPERTY_ENUMERABLE)) &&
        ta_descriptor_field(state, record, TA_FIELD_CONFIGURABLE, ta_pack_value(TA_BOOLEAN, !flags.permanent)) &&
        ta_push_slot(state, ta_record_ref(record));
}

static bool ta_descriptors(ta_tinyscript_invocation *state, unsigned method, ta_property_query query)
{
    uint8_t kind = ta_tag_kind(query.receiver.bits);
    if (kind == TA_NULL || kind == TA_VOID ||
        (method == TA_NATIVE_STATIC_REFLECT_GETOWNPROPERTYDESCRIPTOR && !ta_object_type(kind)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected a property receiver");
    if (!ta_function_properties(state, &query.receiver)) return false;
    if (method != TA_NATIVE_STATIC_OBJECT_GETOWNPROPERTYDESCRIPTORS) {
        ta_key key;
        return ta_property_key(state, query.name, &key) && ta_descriptor_for(state, query.receiver, &key);
    }
    ta_own_source source = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, query.receiver, &source) ||
        !ta_order_properties(state, &source, TA_INTRINSIC_REFLECT_KEYS, &order) ||
        !ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *record = ta_record_at(state, ta_pop(state));
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_key key = ta_ordered_own_slot(&source, &order, i).key;
        if (!ta_make_key(state, &key) || !ta_descriptor_for(state, query.receiver, &key)) return false;
        ta_map_pair field = {.key = key, .value = state->values[--state->value_count].bits};
        field.key.hidden = field.key.read_only = field.key.permanent = field.key.host_owned = false;
        if (!ta_record_put(record, &field, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, ta_record_ref(record));
}

typedef struct { unsigned fields; ta_binary64 values[TA_DESC_COUNT]; } ta_descriptor_input;

static bool ta_desc_has(const ta_descriptor_input *d, unsigned field)
{
    return (d->fields & (1u << field)) != 0;
}

static bool ta_desc_bool(const ta_descriptor_input *d, unsigned field, bool fallback)
{
    return ta_desc_has(d, field) ? ta_unpack_scalar(d->values[field]) != 0 : fallback;
}

static bool ta_to_descriptor(ta_tinyscript_invocation *state, ta_binary64 input, ta_descriptor_input *out)
{
    static const int32_t names[] = {TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE, TA_FIELD_VALUE,
        TA_FIELD_WRITABLE, TA_FIELD_GET, TA_FIELD_SET};
    if (!ta_object_type(ta_tag_kind(input.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Property descriptor must be an object");
    for (unsigned field = 0; field < TA_DESC_COUNT; ++field) {
        ta_binary64 name = ta_pack_value(TA_STRING, names[field]);
        if (!ta_push_slot(state, name) || !ta_push_slot(state, input) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_HAS)) return false;
        if (ta_pop(state) == 0) continue;
        if (!ta_push_slot(state, input) || !ta_push_slot(state, name) ||
            !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
        if (field == TA_DESC_ENUMERABLE || field == TA_DESC_CONFIGURABLE || field == TA_DESC_WRITABLE) {
            if (!ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            out->values[field] = ta_pack_value(TA_BOOLEAN, ta_pop(state));
        } else {
            ta_binary64 value = state->values[--state->value_count];
            uint8_t kind = ta_tag_kind(value.bits);
            if ((field == TA_DESC_GET || field == TA_DESC_SET) && kind != TA_VOID && kind != TA_NATIVE && kind != TA_FUNCTION)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Accessor must be callable or undefined");
            out->values[field] = value;
        }
        out->fields |= 1u << field;
    }
    if ((ta_desc_has(out, TA_DESC_GET) || ta_desc_has(out, TA_DESC_SET)) &&
        (ta_desc_has(out, TA_DESC_VALUE) || ta_desc_has(out, TA_DESC_WRITABLE)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Descriptor mixes data and accessor properties");
    return true;
}

static bool ta_definition_result(ta_tinyscript_invocation *state, unsigned method, ta_binary64 target, bool accepted)
{
    if (method == TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, accepted));
    return accepted ? ta_push_slot(state, target) : ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot redefine property");
}

static bool ta_apply_descriptor(ta_tinyscript_invocation *state, unsigned method, ta_binary64 target,
                                ta_key key, ta_descriptor_input input)
{
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), object = target;
    if (!ta_function_properties(state, &object)) return false;
    uint8_t kind = ta_tag_kind(object.bits);
    ta_record *record = kind == TA_RECORD ? ta_record_at(state, (uint32_t)object.bits) : NULL;
    ta_array *array = kind == TA_ARRAY ? ta_array_at(state, (uint32_t)object.bits) : NULL;
    if (!record && !array) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    bool length = array && key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("length"));
    if (length && ta_desc_has(&input, TA_DESC_VALUE)) {
        if (!ta_push_slot(state, input.values[TA_DESC_VALUE]) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
        double n = ta_pop(state);
        if (!ta_array_length_number(n)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        input.values[TA_DESC_VALUE] = ta_pack_value(TA_NUMBER, (uint32_t)n);
    }
    ta_property_flags flags = {0};
    ta_own_attributes attributes = ta_own_attributes_of(state, object, &key, &flags);
    bool present = attributes != TA_PROPERTY_ABSENT;
    bool enumerable = attributes == TA_PROPERTY_ENUMERABLE;
    bool data = ta_desc_has(&input, TA_DESC_VALUE) || ta_desc_has(&input, TA_DESC_WRITABLE);
    bool accessor = ta_desc_has(&input, TA_DESC_GET) || ta_desc_has(&input, TA_DESC_SET);
    ta_binary64 prior = undef;
    ta_accessor_descriptor methods = {undef, undef};
    bool was_accessor = false;
    if (present) {
        bool found = record ? ta_record_own(record, &key, &prior.bits) : ta_array_own(array, &key, &prior.bits);
        if (!found) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        was_accessor = ta_accessor_pair(state, prior.bits, &methods);
        if (flags.permanent) {
            if (ta_desc_bool(&input, TA_DESC_CONFIGURABLE, false) ||
                ta_desc_bool(&input, TA_DESC_ENUMERABLE, enumerable) != enumerable ||
                (accessor && !was_accessor) || (data && was_accessor))
                return ta_definition_result(state, method, target, false);
            if (was_accessor) {
                bool same = (!ta_desc_has(&input, TA_DESC_GET) || input.values[TA_DESC_GET].bits == methods.get.bits) &&
                    (!ta_desc_has(&input, TA_DESC_SET) || input.values[TA_DESC_SET].bits == methods.set.bits);
                return ta_definition_result(state, method, target, same);
            }
            if (flags.read_only) {
                if (ta_desc_bool(&input, TA_DESC_WRITABLE, false)) return ta_definition_result(state, method, target, false);
                if (ta_desc_has(&input, TA_DESC_VALUE)) {
                    if (!ta_same_value(state, prior, input.values[TA_DESC_VALUE])) return false;
                    if (!(uint32_t)state->values[--state->value_count].bits)
                        return ta_definition_result(state, method, target, false);
                }
                return ta_definition_result(state, method, target, true);
            }
        }
    } else if (record ? record->nonextensible : array->nonextensible)
        return ta_definition_result(state, method, target, false);
    key.hidden = !ta_desc_bool(&input, TA_DESC_ENUMERABLE, enumerable);
    key.permanent = !ta_desc_bool(&input, TA_DESC_CONFIGURABLE, present && !flags.permanent);
    ta_map_pair pair = {.key = key};
    if (accessor || (was_accessor && !data)) {
        if (ta_desc_has(&input, TA_DESC_GET)) methods.get = input.values[TA_DESC_GET];
        if (ta_desc_has(&input, TA_DESC_SET)) methods.set = input.values[TA_DESC_SET];
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = methods})) return false;
        pair.value = ta_pack_value(TA_ACCESSOR, ta_pop(state)).bits;
        pair.key.read_only = methods.set.bits == undef.bits;
        state->has_guest_accessors = true;
        if (record) record->has_own_accessors = true;
        else array->has_own_accessors = true;
    } else {
        pair.value = ta_desc_has(&input, TA_DESC_VALUE) ? input.values[TA_DESC_VALUE].bits : was_accessor ? undef.bits : prior.bits;
        pair.key.read_only = !ta_desc_bool(&input, TA_DESC_WRITABLE, present && !was_accessor && !flags.read_only);
    }
    if (length) {
        bool success = ta_array_resize(array, (uint32_t)(ta_binary64){.bits = pair.value}.number);
        if (pair.key.read_only) array->length_read_only = state->has_read_only_fields = true;
        return ta_definition_result(state, method, target, success);
    }
    if (array) {
        bool extend = ta_array_index(&key) && key.value >= array->length;
        if (extend && array->length_read_only) return ta_definition_result(state, method, target, false);
        if (!ta_map_define(&array->elements, &pair, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (extend) array->length = (uint32_t)key.value + 1;
    } else if (!ta_record_store(record, &pair, &state->managed, true)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    if (pair.key.read_only) state->has_read_only_fields = true;
    ta_invalidate_fields(state);
    return ta_definition_result(state, method, target, true);
}

/* The default fast case never runs a getter. Any observable lookup resumes in
 * the guest implementation, in constructor-then-species order. */
static bool ta_default_array_species(const ta_tinyscript_invocation *state, ta_binary64 list)
{
    if (ta_tag_kind(list.bits) != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return false;
    if (array->elements.dense && !array->prototype.bits && !state->array_prototype) return true;
    ta_key constructor = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    uint64_t value;
    if (!ta_array_lookup(state, array, &constructor, &value) || value == ta_pack_value(TA_VOID, 0).bits) return true;
    if (value != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) return false;
    uint32_t id = state->constructor_properties[TA_CTOR_ARRAY];
    if (!id) return true;
    ta_key species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    ta_accessor_descriptor getter;
    return ta_record_own(ta_record_at(state, id), &species, &value) && ta_accessor_pair(state, value, &getter) &&
           getter.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits;
}

static bool ta_define_array_result(ta_tinyscript_invocation *state)
{
    ta_binary64 v = state->values[--state->value_count], k = state->values[--state->value_count];
    ta_binary64 target = state->values[--state->value_count];
    if (ta_tag_kind(k.bits) != TA_NUMBER || k.number < 0 || !ta_object_type(ta_tag_kind(target.bits)))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_key key = ta_index_key(k.number);
    ta_array *a = ta_tag_kind(target.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(target)) : NULL;
    if (a && ta_array_index(&key) && (a->elements.dense || !ta_set_has(&a->elements, &key))) {
        if (!ta_array_put(state, a, &(ta_map_pair){.key = key, .value = v.bits})) return false;
        if (k.number >= a->length) a->length = (uint32_t)k.number + 1;
    } else {
        const ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
        ta_descriptor_input d = {.fields = (1u << TA_DESC_VALUE) | (1u << TA_DESC_WRITABLE) |
                (1u << TA_DESC_ENUMERABLE) | (1u << TA_DESC_CONFIGURABLE),
            .values = {[TA_DESC_VALUE] = v, [TA_DESC_WRITABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_ENUMERABLE] = yes}};
        if (!ta_apply_descriptor(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, key, d)) return false;
        --state->value_count;
    }
    return ta_push_slot(state, v);
}

static bool ta_define_property(ta_tinyscript_invocation *state, unsigned method, ta_native_arguments args)
{
    ta_binary64 undef = ta_pack_value(TA_VOID, 0), target = args.count ? args.values[0] : undef;
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    ta_key key;
    ta_descriptor_input input = {0};
    if (!ta_property_key(state, args.count > 1 ? args.values[1] : undef, &key) ||
        !ta_to_descriptor(state, args.count > 2 ? args.values[2] : undef, &input)) return false;
    return ta_apply_descriptor(state, method, target, key, input);
}

static bool ta_valid_descriptor(ta_tinyscript_invocation *state, const ta_descriptor_input *input)
{
    for (unsigned i = 0; i < TA_DESC_COUNT; ++i) {
        if (!ta_desc_has(input, i) || i == TA_DESC_VALUE) continue;
        ta_binary64 v = input->values[i];
        if (i == TA_DESC_GET || i == TA_DESC_SET) {
            if (ta_tag_kind(v.bits) != TA_VOID && !ta_callable(v))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Accessor must be callable or undefined");
            if (ta_desc_has(input, TA_DESC_VALUE) || ta_desc_has(input, TA_DESC_WRITABLE))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Descriptor mixes data and accessor properties");
        } else if (ta_tag_kind(v.bits) != TA_BOOLEAN || (uint32_t)v.bits > 1)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return true;
}

enum { TA_DESCRIPTOR_ROW = TA_DESC_COUNT + 2 };
static bool ta_stage_descriptor(ta_tinyscript_invocation *state, ta_binary64 target, const ta_key *key, const ta_descriptor_input *input)
{
    ta_array *log = ta_tag_kind(target.bits) == TA_ARRAY ? ta_array_at(state, (uint32_t)target.bits) : NULL;
    if (!log || !log->descriptor_log || !log->elements.dense || log->length != log->elements.size)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (log->length > UINT32_MAX - TA_DESCRIPTOR_ROW) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    for (unsigned i = 0; i < TA_DESCRIPTOR_ROW; ++i) {
        ta_binary64 value;
        if (i == 0) value = ta_pack_value(key->type, key->value);
        else if (i == 1) value = ta_pack_value(TA_NUMBER, input->fields);
        else value = ta_desc_has(input, i - 2) ? input->values[i - 2] : ta_pack_value(TA_VOID, 0);
        ta_map_pair item = {.key = ta_index_key(log->length), .value = value.bits};
        if (!ta_map_put(&log->elements, &item, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ++log->length;
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_apply_staged_properties(ta_tinyscript_invocation *state)
{
    ta_array *log = ta_array_at(state, ta_pop(state));
    if (!log || !log->descriptor_log || !log->elements.dense || !log->length || log->length != log->elements.size ||
        (log->length - 1) % TA_DESCRIPTOR_ROW) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 target = {.bits = log->elements.values[0]};
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    uint32_t length = log->length;
    for (uint32_t row = 1; row < length; row += TA_DESCRIPTOR_ROW) {
        const uint64_t *cells = log->elements.values + row;
        ta_binary64 mask = {.bits = cells[1]};
        if (!(mask.number >= 0 && mask.number < (1u << TA_DESC_COUNT)) || (unsigned)mask.number != mask.number)
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_descriptor_input input = {.fields = (unsigned)mask.number};
        ta_copy(input.values, cells + 2, TA_DESC_COUNT * sizeof *cells);
        ta_key key;
        if (!ta_valid_descriptor(state, &input) || !ta_property_key(state, (ta_binary64){.bits = cells[0]}, &key) ||
            !ta_apply_descriptor(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, key, input)) return false;
        --state->value_count;
    }
    return true;
}

static bool ta_finish_descriptor(ta_tinyscript_invocation *state)
{
    uint32_t mode = (uint32_t)(int32_t)ta_pop(state);
    if (mode > TA_DEFINE_STAGE) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_descriptor_input input = {.fields = (uint32_t)ta_pop(state)};
    if (input.fields >= (1u << TA_DESC_COUNT)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (unsigned i = TA_DESC_COUNT; i > 0; --i) input.values[i - 1] = state->values[--state->value_count];
    ta_binary64 name = state->values[--state->value_count], target = state->values[--state->value_count];
    if (!ta_object_type(ta_tag_kind(target.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    if (!ta_valid_descriptor(state, &input)) return false;
    if (mode == TA_DEFINE_STAGE) return ta_stage_descriptor(state, target, &key, &input);
    return ta_apply_descriptor(state, mode == TA_DEFINE_REFLECT ? TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY : TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY,
                               target, key, input);
}

static bool ta_regexp_prototype(ta_tinyscript_invocation *state)
{
    if (state->regexp_prototype) return ta_push(state, state->regexp_prototype);
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *proto = ta_record_at(state, ta_pop(state));
    if (!ta_hidden_field(state, proto, ta_native_key(TA_NATIVE_PROTO_REGEXP_TEST), ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_TEST)) ||
        !ta_hidden_field(state, proto, ta_protocol_key(TA_WELL_KNOWN_SEARCH), ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_REGEXP_SEARCH))) return false;
    ta_key source = ta_fixed_key(TA_FIELD_REGEX_SOURCE), flags = ta_fixed_key(TA_FIELD_REGEX_FLAGS);
    source.read_only = true;
    flags.read_only = true;
    if (!ta_hidden_field(state, proto, source, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_SOURCE_GETTER}) ||
        !ta_hidden_field(state, proto, flags, (ta_binary64){.bits = ta_tag_prefix(0) | TA_REGEX_FLAGS_GETTER})) return false;
    state->regexp_prototype = proto->identity;
    return ta_push(state, proto->identity);
}

static bool ta_regexp_object(ta_tinyscript_invocation *state)
{
    uint32_t offset = (uint32_t)(int32_t)ta_pop(state);
    ta_bytes image = state->module->data;
    if (!offset || offset > image.length || image.length - offset < 28) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_regexp_prototype(state)) return false;
    ta_record *proto = ta_record_at(state, ta_pop(state));
    if (!ta_new_record(state, proto, NULL)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    ta_record *obj = ta_record_at(state, handle);
    ta_object *entry = ta_object_at(state, handle, TA_OBJECT_RECORD);
    entry->value.ordinary.regexp = offset;
    ta_key last = ta_fixed_key(TA_FIELD_LAST_INDEX);
    last.permanent = true;
    if (!ta_hidden_field(state, obj, last, ta_pack_value(TA_NUMBER, 0))) return false;
    return ta_push(state, handle);
}

static bool ta_global_object(ta_tinyscript_invocation *state)
{
    if (state->global_object) return ta_push(state, state->global_object);
    if (!ta_ensure_root(state) || !ta_new_record(state, state->root, NULL)) return false;
    ta_record *global = ta_record_at(state, ta_pop(state));
    ta_key undef = {.permanent = true, .read_only = true, .type = TA_STRING, .value = TA_NAME_REFERENCE + TA_NAME_UNDEFINED,
        .tail = ta_type_name_units(TA_NAME_UNDEFINED)};
    ta_key nan = ta_index_key(ta_binary64_nan()), infinity = ta_index_key(ta_binary64_infinity());
    nan.permanent = nan.read_only = infinity.permanent = infinity.read_only = true;
    if (!ta_hidden_field(state, global, ta_fixed_key(TA_FIELD_GLOBAL_THIS), ta_pack_value(TA_RECORD, global->identity)) ||
        !ta_hidden_field(state, global, undef, ta_pack_value(TA_VOID, 0)) ||
        !ta_hidden_field(state, global, nan, ta_pack_value(TA_NUMBER, ta_binary64_nan())) ||
        !ta_hidden_field(state, global, infinity, ta_pack_value(TA_NUMBER, ta_binary64_infinity())))
        return false;
    for (size_t i = 1; i < sizeof ta_initial_globals; ++i) {
        unsigned id = ta_initial_globals[i];
        if (!ta_hidden_field(state, global, ta_native_key(id), ta_pack_value(TA_NATIVE, id))) return false;
    }
    if (!ta_get_math_object(state) ||
        !ta_hidden_field(state, global, ta_fixed_key(TA_FIELD_MATH), ta_pack_value(TA_RECORD, ta_pop(state)))) return false;
    state->global_object = global->identity;
    return ta_push(state, global->identity);
}

ta_tinyscript_status ta_tinyscript_bind_global(ta_tinyscript_invocation *realm, uint32_t name_slot, uint32_t value_slot)
{
    if (!ta_between_calls(realm) || name_slot >= realm->slot_count || value_slot >= realm->slot_count ||
        ta_tag_kind(realm->slots[name_slot].bits) != TA_STRING) return TA_TINYSCRIPT_INVALID;
    uint32_t previous = realm->status;
    ta_tinyscript_status status = TA_TINYSCRIPT_OK;
    realm->value_count = 0;
    ta_map_pair field = {.value = realm->slots[value_slot].bits};
    if (!ta_global_object(realm) || !ta_property_key(realm, realm->slots[name_slot], &field.key)) {
        status = realm->status;
    } else {
        ta_record *global = ta_record_at(realm, ta_pop(realm));
        const ta_key *stored = ta_own_key(global, &field.key);
        if ((!stored && global->nonextensible) || (stored && !stored->host_owned)) status = TA_TINYSCRIPT_INVALID;
        else {
            field.key.hidden = true;
            field.key.host_owned = true;
            if (ta_record_put(global, &field, &realm->managed)) {
                realm->host_globals = true;
                ta_invalidate_fields(realm);
            } else status = TA_TINYSCRIPT_LIMIT;
        }
    }
    realm->value_count = 0;
    realm->status = previous;
    return status;
}

/* A private record holds lexical values and remembers names declared with
 * var. Object properties with the same spelling retain independent values. */
static uint64_t ta_var_marker(void) { return ta_tag_prefix(0) | 1; }

static bool ta_environment_request(ta_tinyscript_invocation *state, uint32_t mode, ta_binary64 name)
{
    ta_map_pair entry = {0};
    if (!ta_property_key(state, name, &entry.key) || !ta_global_object(state)) return false;
    ta_record *global = ta_record_at(state, ta_pop(state));
    ta_record *env = ta_record_at(state, state->script_environment);
    bool declared = env && ta_record_own(env, &entry.key, &entry.value);
    bool lexical = declared && entry.value != ta_var_marker();
    if (mode == TA_ENV_DELETE) {
        bool deleted = false;
        if (!lexical && !ta_delete_own(state, ta_record_ref(global), &entry.key, &deleted)) return false;
        if (declared && deleted && !ta_remove_own_record(state, env, &entry.key)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, deleted));
    }
    if (mode <= TA_ENV_PRESENT) {
        bool found = lexical || ta_record_lookup(state, global, &entry.key, &entry.value);
        if (mode == TA_ENV_PRESENT) return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, found));
        if (!found && mode == TA_ENV_READ) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Identifier is not defined");
        if (lexical && entry.value == ta_tag_prefix(0)) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Lexical binding is uninitialized");
        if (!lexical && entry.value == ta_tag_prefix(0)) entry.value = global->prototype.bits;
        if (!lexical && found && ta_tag_kind(entry.value) == TA_ACCESSOR) {
            ta_accessor_call call = {0};
            return ta_push_slot(state, (ta_binary64){.bits = entry.value}) &&
                ta_get_plan(state, ta_record_ref(global), &call) && ta_complete_access(state, &call);
        }
        return ta_push_slot(state, (ta_binary64){.bits = found ? entry.value : ta_tag_prefix(TA_VOID)});
    }
    if (mode > TA_ENV_CREATE_CONST) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (mode <= TA_ENV_CHECK_CONST) {
        bool new_lexical = mode >= TA_ENV_CHECK_LET;
        if (lexical || (new_lexical && (declared || ta_readonly_property(state, ta_record_ref(global), &entry.key))))
            return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Conflicting global declaration");
        if (!new_lexical && global->nonextensible && !ta_own_key(global, &entry.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot declare a property on a non-extensible global");
        if (mode == TA_ENV_CHECK_FUNCTION && ta_readonly_property(state, ta_record_ref(global), &entry.key))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot declare function on protected global");
    } else if (!declared) {
        entry.value = mode >= TA_ENV_CREATE_LET ? ta_tag_prefix(0) : ta_var_marker();
        entry.key.immutable_binding = mode == TA_ENV_CREATE_CONST;
        if (!env) {
            if (!ta_new_record(state, NULL, &entry)) return false;
            state->script_environment = (uint32_t)ta_pop(state);
        } else if (!ta_record_put(env, &entry, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_script_environment(ta_tinyscript_invocation *state)
{
    uint32_t mode = (uint32_t)ta_pop(state);
    return ta_environment_request(state, mode, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* Bare builtin names are ordinary realm bindings. A pristine realm already
 * knows their values, so reading one need not allocate the global object. */
static bool ta_read_intrinsic_binding(ta_tinyscript_invocation *state)
{
    unsigned id = (uint32_t)(int32_t)ta_pop(state);
    if (id == 0 || id >= TA_NATIVE_COUNT || !ta_initial_binding[id])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!state->global_object && !state->script_environment)
        return ta_push_slot(state, ta_pack_value(TA_NATIVE, id));
    return ta_environment_request(state, TA_ENV_READ, ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + (int32_t)id));
}

/* The guard performs no user calls. A false result leaves all observable
 * property lookup and argument evaluation to the ordinary call arm. */
static bool ta_constructor_original(ta_tinyscript_invocation *state)
{
    ta_key name = {.type = TA_STRING, .value = ta_pop(state)};
    /* Even a read from a fresh array can invoke an inherited getter which
     * replaces a binding used later in this otherwise scalar kernel. */
    if (state->has_guest_accessors) return ta_push(state, 0);
    if (!ta_make_key(state, &name)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (unsigned slot = 1; slot < TA_CTOR_COUNT; ++slot) {
        uint32_t id = ta_constructors[slot].id;
        ta_key key = ta_native_key(id);
        if (!ta_same_property(&name, &key)) continue;
        if (!state->global_object) return ta_push(state, 1);
        uint64_t value;
        const ta_record *env = ta_record_at(state, state->script_environment);
        if (env && ta_record_own(env, &key, &value) && value != ta_var_marker()) return ta_push(state, 0);
        return ta_push(state, ta_record_own(ta_record_at(state, state->global_object), &key, &value) &&
            value == ta_pack_value(TA_NATIVE, id).bits);
    }
    return ta_push(state, 0);
}

static bool ta_math_original(ta_tinyscript_invocation *state)
{
    int32_t name = (int32_t)ta_pop(state);
    /* Even a read from a fresh array can invoke an inherited getter which
     * replaces a binding used later in this otherwise scalar kernel. */
    if (state->has_guest_accessors) return ta_push(state, 0);
    if (!state->global_object) return ta_push(state, 1);
    ta_key math = ta_fixed_key(TA_FIELD_MATH);
    uint64_t value;
    const ta_record *env = ta_record_at(state, state->script_environment);
    const ta_record *global = ta_record_at(state, state->global_object);
    if ((env && ta_record_own(env, &math, &value) && value != ta_var_marker()) ||
        !ta_record_own(global, &math, &value) || value != ta_pack_value(TA_RECORD, state->math_object).bits)
        return ta_push(state, 0);
    ta_key member = {.type = TA_STRING, .value = name};
    if (!ta_make_key(state, &member)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_record_own(ta_record_at(state, state->math_object), &member, &value) ||
        ta_tag_kind(value) != TA_NATIVE) return ta_push(state, 0);
    for (unsigned i = 0; i < sizeof ta_math_functions; ++i) {
        unsigned id = ta_math_functions[i];
        if (value != ta_pack_value(TA_NATIVE, id).bits) continue;
        ta_key expected = ta_native_key(id);
        return ta_push(state, ta_same_property(&member, &expected));
    }
    return ta_push(state, 0);
}

static bool ta_global_binding(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 name = ta_pack_value(TA_STRING, ta_pop(state));
    if (!ta_global_object(state)) return false;
    uint32_t handle = (uint32_t)ta_pop(state);
    if (intrinsic == TA_INTRINSIC_GLOBAL_DECLARE) {
        ta_record *global = ta_record_at(state, handle);
        ta_map_pair field = {.value = ta_tag_prefix(TA_VOID)};
        if (!ta_property_key(state, name, &field.key)) return false;
        if (ta_record_own(global, &field.key, &(uint64_t){0})) return true;
        field.key.permanent = true;
        if (!ta_put_data_field(state, global, &field)) return false;
        ta_invalidate_fields(state);
        return true;
    }
    ta_binary64 value = state->values[--state->value_count];
    if (state->script_environment) {
        ta_record *env = ta_record_at(state, state->script_environment);
        ta_map_pair field = {0};
        if (!ta_property_key(state, name, &field.key)) return false;
        if (ta_record_own(env, &field.key, &field.value) && field.value != ta_var_marker()) {
            if (intrinsic == TA_INTRINSIC_INITIALIZE_LEXICAL) {
                if (field.value != ta_tag_prefix(0)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            } else {
                if (field.value == ta_tag_prefix(0)) return ta_language_error(state, TA_ERROR_REFERENCEERROR, "Lexical binding is uninitialized");
                if (ta_own_key(env, &field.key)->immutable_binding)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Assignment to const");
            }
            field.value = value.bits;
            return ta_record_put(env, &field, &state->managed) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
    }
    if (intrinsic == TA_INTRINSIC_INITIALIZE_LEXICAL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, ta_pack_value(TA_RECORD, handle)) || !ta_push_slot(state, name) ||
        !ta_push_slot(state, value) || !ta_property_access(state, TA_INTRINSIC_PROPERTY_WRITE)) return false;
    --state->value_count;
    return true;
}

static bool ta_ensure_error_prototype(ta_tinyscript_invocation *state, unsigned kind)
{
    if (!ta_ensure_root(state)) return false;
    for (unsigned index = TA_ERROR_ERROR;; index = kind) {
        if (!state->error_prototypes[index]) {
            ta_record *base = index == TA_ERROR_ERROR ? state->root : ta_record_at(state, state->error_prototypes[TA_ERROR_ERROR]);
            if (!ta_new_record(state, base, NULL)) return false;
            ta_record *proto = ta_record_at(state, ta_pop(state));
            if (!ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_NAME), ta_pack_value(TA_STRING, TA_ERROR_NAME_REFERENCE + (int32_t)index)) ||
                !ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_MESSAGE), ta_pack_value(TA_STRING, INT32_MIN))) return false;
            if (!ta_hidden_field(state, proto, ta_fixed_key(TA_FIELD_CONSTRUCTOR), ta_pack_value(TA_NATIVE, ta_error_constructors[index]))) return false;
            if (index == TA_ERROR_ERROR && !ta_hidden_field(state, proto, ta_native_key(TA_NATIVE_TOSTRING),
                    ta_pack_value(TA_NATIVE, TA_NATIVE_ERROR_TOSTRING))) return false;
            state->error_prototypes[index] = proto->identity;
        }
        if (index == kind) return true;
    }
}

static uint32_t ta_integer_bits(double value)
{
    return (uint32_t)(int32_t)value;
}

/* The largest valid branch table is shorter than UINT32_MAX. A negative
 * offset wraps past its end, just like Wasm's unsigned table selector. */
static double ta_number_case_index(double value, double lower)
{
    if (!(value >= INT32_MIN && value <= INT32_MAX) || (int32_t)value != value) return -1;
    return (int32_t)((uint32_t)(int32_t)value - ta_integer_bits(lower));
}

static bool ta_make_error(ta_tinyscript_invocation *state, ta_binary64 prototype, ta_binary64 message)
{
    if (!ta_new_record(state, NULL, NULL)) return false;
    ta_object *object = state->objects - (uint32_t)state->values[state->value_count - 1].number;
    object->value.ordinary.error = true;
    ta_record *error = object->value.ordinary.record;
    error->prototype = prototype;
    if (ta_tag_kind(message.bits) != TA_VOID) {
        if (ta_tag_kind(message.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, message)) return false;
        if (!ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_MESSAGE), ta_pack_value(TA_STRING, ta_pop(state)))) return false;
    }
    return true;
}

/* A native data field can be copied immediately. For an accessor, install
 * the ordinary hidden destination and let the WASM continuation call Get on
 * the original options object before it requests the first iterator value. */
static bool ta_error_cause(ta_tinyscript_invocation *state, ta_record *error, ta_binary64 options, ta_binary64 *deferred)
{
    if (!ta_object_type(ta_tag_kind(options.bits))) return true;
    ta_binary64 owner = options, cause;
    if (!ta_function_properties(state, &owner)) return false;
    ta_key key = ta_fixed_key(TA_FIELD_CAUSE);
    if (!ta_chain_lookup(state, owner, &key, &cause.bits, NULL)) return true;
    ta_accessor_descriptor descriptor;
    if (ta_accessor_pair(state, cause.bits, &descriptor)) {
        if (ta_tag_kind(descriptor.get.bits) != TA_VOID) {
            if (!deferred) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            *deferred = options;
        }
        cause = ta_pack_value(TA_VOID, 0);
    }
    return ta_hidden_field(state, error, key, cause);
}

static bool ta_invoke_error(ta_tinyscript_invocation *state, unsigned kind, ta_native_arguments args, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits))) {
        if (!ta_ensure_error_prototype(state, kind)) return false;
        prototype = ta_pack_value(TA_RECORD, state->error_prototypes[kind]);
    }
    ta_binary64 absent = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = args.count ? args.values[0] : absent, second = args.count > 1 ? args.values[1] : absent;
    if (kind == TA_ERROR_AGGREGATEERROR) {
        if (!ta_make_error(state, prototype, second)) return false;
    } else if (kind == TA_ERROR_SUPPRESSEDERROR) {
        if (!ta_make_error(state, prototype, args.count > 2 ? args.values[2] : absent)) return false;
        ta_record *error = ta_record_at(state, state->values[state->value_count - 1].number);
        if (!ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_ERROR), first) ||
            !ta_hidden_field(state, error, ta_fixed_key(TA_FIELD_SUPPRESSED), second)) return false;
    } else if (!ta_make_error(state, prototype, first)) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

static bool ta_error_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 options = {0}, message = {0};
    if (intrinsic == TA_INTRINSIC_ERROR_IS_ERROR) {
        ta_binary64 value = state->values[--state->value_count];
        const ta_object *object = ta_tag_kind(value.bits) == TA_RECORD ?
            ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD) : NULL;
        return ta_push(state, object && object->value.ordinary.error);
    }
    if (intrinsic == TA_INTRINSIC_ERROR_NEW) {
        options = state->values[--state->value_count];
        message = state->values[--state->value_count];
    }
    uint32_t kind = ta_integer_bits(ta_pop(state));
    if (!kind || kind >= TA_ERROR_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_ensure_error_prototype(state, kind)) return false;
    uint32_t prototype = state->error_prototypes[kind];
    if (intrinsic == TA_INTRINSIC_ERROR_PROTOTYPE) return ta_push(state, prototype);
    if (!ta_make_error(state, ta_pack_value(TA_RECORD, prototype), message)) return false;
    return ta_error_cause(state, ta_record_at(state, state->values[state->value_count - 1].number), options, NULL);
}

/* SetFunctionName consumes the evaluated property key once. In particular
 * a computed Symbol with no description yields an empty function name. */
static bool ta_name_new_function(ta_tinyscript_invocation *state, ta_binary64 function, ta_binary64 key, uint32_t accessor)
{
    if (!ta_function_properties(state, &function)) return false;
    ta_binary64 name = key;
    if (ta_tag_kind(key.bits) == TA_SYMBOL) {
        ta_symbol symbol;
        if (!ta_read_symbol(state, ta_unpack_scalar(key), &symbol)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        name = ta_pack_value(TA_STRING, (double)INT32_MIN);
        if (ta_tag_kind(symbol.description) != TA_VOID) {
            uint32_t first = state->value_count;
            if (!ta_push(state, (double)INT32_MIN + 1 + '[') ||
                !ta_push(state, ta_unpack_scalar((ta_binary64){.bits = symbol.description})) ||
                !ta_push(state, (double)INT32_MIN + 1 + ']') || !ta_join_text_parts(state, first)) return false;
            name = state->values[--state->value_count];
        }
    } else if (ta_tag_kind(key.bits) != TA_STRING) {
        if (!ta_value_string(state, key)) return false;
        name = ta_pack_value(TA_STRING, ta_pop(state));
    }
    if (accessor) {
        uint32_t first = state->value_count;
        if (!ta_push(state, accessor == TA_METHOD_GET ? TA_FIELD_GET : TA_FIELD_SET) ||
            !ta_push(state, (double)INT32_MIN + 1 + ' ') || !ta_push(state, ta_unpack_scalar(name)) ||
            !ta_join_text_parts(state, first)) return false;
        name = state->values[--state->value_count];
    }
    return ta_hidden_field(state, ta_record_at(state, (uint32_t)function.bits), ta_fixed_key(TA_FIELD_NAME), name);
}

/* Class heritage is evaluated once per class definition. Constructor and
 * instance prototype chains have distinct roots for `extends null`. */
static bool ta_link_class(ta_tinyscript_invocation *state)
{
    double ref = ta_pop(state);
    ta_binary64 parent = state->values[--state->value_count];
    ta_binary64 ctor = ta_pack_value(TA_FUNCTION, ref), proto, inherited = ta_pack_value(TA_NULL, 0);
    if (ta_tag_kind(parent.bits) != TA_NULL) {
        if (!ta_require_constructor(state, parent) || !ta_constructor_prototype(state, parent, &inherited)) return false;
        if (ta_tag_kind(inherited.bits) != TA_NULL && !ta_object_type(ta_tag_kind(inherited.bits)))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Superclass prototype must be an object or null");
    }
    if (!ta_constructor_prototype(state, ctor, &proto) || !ta_function_properties(state, &ctor)) return false;
    ta_record_at(state, ta_unpack_scalar(proto))->prototype = inherited;
    if (ta_tag_kind(parent.bits) != TA_NULL) ta_record_at(state, ta_unpack_scalar(ctor))->prototype = parent;
    ta_invalidate_fields(state);
    return ta_push(state, ref);
}

static bool ta_super_constructor(ta_tinyscript_invocation *state)
{
    ta_binary64 callee = state->values[--state->value_count];
    if (!ta_function_properties(state, &callee)) return false;
    return ta_push_slot(state, ta_record_at(state, ta_unpack_scalar(callee))->prototype);
}

static bool ta_derived_receiver(ta_tinyscript_invocation *state, bool bind)
{
    ta_binary64 result;
    ta_object *cell;
    if (bind) {
        result = state->values[--state->value_count];
        cell = ta_cell_at(state, ta_pop(state));
    } else {
        cell = ta_cell_at(state, ta_pop(state));
        result = state->values[--state->value_count];
    }
    if (!cell) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (bind) {
        if (cell->value.cell != ta_tag_prefix(0))
            return ta_language_error(state, TA_ERROR_REFERENCEERROR, "super() already initialized this");
        cell->value.cell = result.bits;
    } else if (!ta_object_type(ta_tag_kind(result.bits))) {
        if (ta_tag_kind(result.bits) != TA_VOID)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Derived constructor returned a primitive");
        if (cell->value.cell == ta_tag_prefix(0))
            return ta_language_error(state, TA_ERROR_REFERENCEERROR, "super() has not initialized this");
        result.bits = cell->value.cell;
    }
    return ta_push_slot(state, result);
}

static bool ta_register_class_field(ta_tinyscript_invocation *state)
{
    bool is_static = ta_pop(state) != 0;
    ta_array *fields = ta_array_at(state, ta_pop(state));
    double initializer = ta_pop(state);
    ta_binary64 name = state->values[--state->value_count];
    double ctor = ta_pop(state);
    if (!fields || fields->length > UINT32_MAX - 2) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 method = ta_pack_value(initializer != 0 ? TA_FUNCTION : TA_VOID, initializer);
    if (initializer != 0) {
        ta_binary64 home = ta_pack_value(TA_FUNCTION, ctor);
        if (!is_static && !ta_constructor_prototype(state, home, &home)) return false;
        if (!ta_install_home(state, method, home)) return false;
    }
    ta_map_pair key = {.key = ta_index_key(fields->length), .value = name.bits};
    ta_map_pair value = {.key = ta_index_key(fields->length + 1), .value = method.bits};
    if (!ta_array_put(state, fields, &key) || !ta_array_put(state, fields, &value)) return false;
    fields->length += 2;
    return ta_push(state, ctor);
}

/* DefineField always creates an own data property, including when a
 * superclass has a setter or a constructor returned a foreign object. */
static bool ta_define_public_field(ta_tinyscript_invocation *state)
{
    bool assign_name = ta_pop(state) != 0;
    ta_binary64 value = state->values[--state->value_count], name = state->values[--state->value_count];
    ta_binary64 receiver = state->values[--state->value_count];
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    if (assign_name && !ta_name_new_function(state, value, name, 0)) return false;
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, true);
    ta_descriptor_input descriptor = {.fields = (1u << TA_DESC_GET) - 1u,
        .values = {[TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes, [TA_DESC_VALUE] = value}};
    if (!ta_apply_descriptor(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, receiver, key, descriptor)) return false;
    --state->value_count;
    return true;
}

static bool ta_define_class_method(ta_tinyscript_invocation *state)
{
    uint32_t flags = (uint32_t)ta_pop(state);
    bool is_static = (flags & TA_METHOD_STATIC) != 0, literal = (flags & TA_METHOD_LITERAL) != 0;
    uint32_t accessor = flags & (TA_METHOD_GET | TA_METHOD_SET);
    ta_binary64 method = ta_pack_value(TA_FUNCTION, ta_pop(state));
    ta_binary64 name = state->values[--state->value_count];
    double ref = ta_pop(state);
    ta_binary64 target = ta_pack_value(literal ? TA_RECORD : TA_FUNCTION, ref);
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    if (is_static) {
        if (key.type == TA_STRING && ta_equals_ascii(key.tail, ta_text("prototype")))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot redefine class prototype");
        if (!ta_function_properties(state, &target)) return false;
    } else if (!literal && !ta_constructor_prototype(state, target, &target)) return false;
    ta_binary64 home = is_static ? ta_pack_value(TA_FUNCTION, ref) : target;
    if (!ta_install_home(state, method, home) || !ta_name_new_function(state, method, name, accessor)) return false;
    unsigned field = accessor == TA_METHOD_GET ? TA_DESC_GET : accessor == TA_METHOD_SET ? TA_DESC_SET : TA_DESC_VALUE;
    ta_descriptor_input descriptor = {.fields = (1u << field) | (1u << TA_DESC_CONFIGURABLE) | (1u << TA_DESC_ENUMERABLE)};
    descriptor.values[field] = method;
    descriptor.values[TA_DESC_CONFIGURABLE] = ta_pack_value(TA_BOOLEAN, true);
    descriptor.values[TA_DESC_ENUMERABLE] = ta_pack_value(TA_BOOLEAN, literal);
    if (!accessor) {
        descriptor.fields |= 1u << TA_DESC_WRITABLE;
        descriptor.values[TA_DESC_WRITABLE] = ta_pack_value(TA_BOOLEAN, true);
    }
    if (!ta_apply_descriptor(state, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, home, key, descriptor)) return false;
    --state->value_count; /* DefineProperty returns the home. The enclosing literal retains its constructor or record. */
    return ta_push(state, ref);
}

/* Prepare each descriptor once. It borrows the same immutable UTF-16 bytes
 * as the rest of the module and is shared by all instances and realms.
 * The high identity bit separates image layouts from managed layout handles. */
static bool ta_prepare_layouts(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->layout_records.data) return true;
    ta_input input = {.bytes = module->layout_records};
    uint32_t total = ta_unsigned(&input);
    if (!total || total > (input.bytes.length - input.position) / 2 ||
        total > INT32_MAX || total > (arena->capacity - arena->used) / sizeof *module->literal_layouts) return false;
    module->literal_layouts = ta_allocate(arena, total * sizeof *module->literal_layouts, _Alignof(const ta_record_shape *));
    if (!module->literal_layouts) return false;
    module->layout_count = total;
    while (total) {
        uint32_t count = ta_unsigned(&input);
        if (!count || count > TA_LITERAL_FIELDS) return false;
        size_t bytes = sizeof(ta_record_shape) + count * sizeof(ta_key);
        ta_record_shape *shape = ta_allocate(arena, bytes, _Alignof(ta_record_shape));
        if (!shape) return false;
        *shape = (ta_record_shape){.identity = UINT32_C(0x80000000) | --total};
        module->literal_layouts[total] = shape;
        for (unsigned i = 0; i < count; ++i) {
            uint32_t ref = ta_unsigned(&input);
            ta_bytes name;
            if (input.failed || ref > INT32_MAX || !ta_literal_utf16_at(module->data, ref, &name) || !ta_image_field_name(name))
                return false;
            ta_key key = {.type = TA_STRING, .value = ref};
            ta_string_key_units(&key, name);
            if (ta_shape_find(shape, &key) < shape->count) return false;
            shape->keys[shape->count++] = key;
        }
    }
    return !input.failed && input.position == input.bytes.length;
}

static bool ta_construct_literal(ta_tinyscript_invocation *state, unsigned count)
{
    uint32_t base = state->value_count - count - 1;
    uint32_t descriptor = (uint32_t)(int32_t)state->values[base].number;
    if (descriptor >= state->module->layout_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_record_shape *shape = state->module->literal_layouts[descriptor];
    if (shape->count != count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_ensure_root(state)) return false;
    ta_record *record = ta_record_storage(state, state->root);
    if (!record) return false;
    if (count <= TA_INLINE_FIELDS) {
        for (unsigned i = 0; i < count; ++i)
            record->fields[i] = (ta_map_pair){.key = shape->keys[i], .value = state->values[base + 1 + i].bits};
        record->field_count = (uint8_t)count;
    } else {
        if (count > TA_SHAPE_INLINE) {
            size_t bytes = ta_overflow_capacity(count) * sizeof(uint64_t);
            record->compact.overflow = ta_allocate(&state->managed, bytes, _Alignof(uint64_t));
            if (!record->compact.overflow) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        }
        record->compact.shape = shape;
        for (unsigned i = 0; i < count; ++i) *ta_field_address(record, i) = state->values[base + 1 + i].bits;
        record->field_count = TA_RECORD_SHAPED;
    }
    state->value_count = base;
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD, .value.ordinary.record = record});
}

static bool ta_literal_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_OBJECT_ROOT || intrinsic == TA_INTRINSIC_OBJECT_LITERAL || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD) {
        if (!ta_ensure_root(state)) return false;
        if (intrinsic == TA_INTRINSIC_OBJECT_ROOT) return ta_push(state, state->root->identity);
        if (intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD) {
            ta_map_pair pair = {.value = state->values[--state->value_count].bits};
            int32_t name = (int32_t)ta_pop(state);
            if (!ta_property_key(state, ta_pack_value(TA_STRING, name), &pair.key)) return false;
            if (!ta_new_record(state, state->root, &pair)) return false;
            double ref = state->values[state->value_count - 1].number;
            return ta_install_home(state, (ta_binary64){.bits = pair.value}, ta_pack_value(TA_RECORD, ref));
        }
        return ta_new_record(state, state->root, NULL);
    }
    ta_binary64 value = state->values[--state->value_count];
    if (intrinsic == TA_INTRINSIC_PROPERTY_NAME) {
        if (ta_object_type(ta_tag_kind(value.bits))) {
            ta_key key;
            if (!ta_property_key(state, value, &key)) return false;
            value = ta_pack_value(key.type, key.value);
        }
        return ta_push_slot(state, value);
    }
    ta_binary64 name = state->values[--state->value_count];
    double ref = ta_pop(state);
    ta_record *record = ta_record_at(state, ref);
    if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_OBJECT_LITERAL_PROTO) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_NULL || kind == TA_RECORD || kind == TA_ARRAY || ta_callable(value)) {
            if (!ta_change_parent(state, ta_record_ref(record), value)) return false;
        } else if (ta_object_type(kind)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    } else {
        if (intrinsic == TA_INTRINSIC_OBJECT_DEFINE_NAMED && !ta_name_new_function(state, value, name, 0)) return false;
        ta_map_pair pair = {.value = value.bits};
        if (!ta_property_key(state, name, &pair.key)) return false;
        /* A later data definition replaces a getter-only descriptor with a
         * writable data property; an ordinary assignment would keep its flags. */
        uint64_t prior;
        if (state->has_guest_accessors && ta_record_own(record, &pair.key, &prior) && ta_tag_kind(prior) == TA_ACCESSOR) {
            if (!ta_record_store(record, &pair, &state->managed, true)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_put_data_field(state, record, &pair)) return false;
        if (!ta_install_home(state, value, ta_record_ref(record))) return false;
    }
    ta_invalidate_fields(state);
    return ta_push(state, ref);
}

static ta_tinyscript_status ta_cbor_text_value(ta_tinyscript_invocation *state, ta_bytes *input, ta_binary64 *value)
{
    ta_bytes bytes;
    if (!ta_cbor_read_span(input, TA_CBOR_TEXT, &bytes)) return TA_TINYSCRIPT_INVALID;
    if (bytes.length > SIZE_MAX / 2 || bytes.length > INT32_MAX) return TA_TINYSCRIPT_LIMIT;
    size_t mark = state->managed.used;
    ta_buffer units = {.capacity = bytes.length * 2};
    units.data = ta_allocate(&state->managed, units.capacity, 1);
    if (!units.data) return TA_TINYSCRIPT_LIMIT;
    ta_tinyscript_status status = ta_tinyscript_decode_utf8(bytes, &units);
    if (status != TA_TINYSCRIPT_OK) return status;
    if (units.length <= 2) {
        double ref = INT32_MIN;
        if (units.length) ref += 1u + units.data[0] + ((uint32_t)units.data[1] << 8);
        *value = ta_pack_value(TA_STRING, ref);
        state->managed.used = mark;
        return TA_TINYSCRIPT_OK;
    }
    state->managed.used = mark + units.length;
    units.capacity = units.length;
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return TA_TINYSCRIPT_LIMIT;
    *storage = units;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, units.length}}))
        return state->status;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return TA_TINYSCRIPT_OK;
}

static ta_tinyscript_status ta_cbor_scalar(ta_tinyscript_invocation *state, ta_bytes *input, ta_binary64 *value)
{
    uint8_t head = input->data[0], major = head >> 5;
    if (major == TA_CBOR_TEXT) return ta_cbor_text_value(state, input, value);
    if (major < TA_CBOR_BYTES) {
        uint64_t magnitude;
        if (!ta_cbor_read_head(input, major, &magnitude)) return TA_TINYSCRIPT_INVALID;
        if (magnitude <= UINT64_C(9007199254740991) - major) {
            value->number = major ? -1.0 - (double)magnitude : (double)magnitude;
            return TA_TINYSCRIPT_OK;
        }
        uint8_t bytes[8];
        for (unsigned i = 0; i < 8; ++i) bytes[7 - i] = (uint8_t)(magnitude >> (8 * i));
        if (!ta_managed_store(state, ta_bigint_decode(&state->managed, (ta_bytes){bytes, sizeof bytes},
                major ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))) return state->status;
        *value = ta_pack_value(TA_BIGINT, ta_pop(state));
        return TA_TINYSCRIPT_OK;
    }
    if (head >= 0xf4 && head <= 0xf7) {
        *value = ta_pack_value(head == 0xf7 ? TA_VOID : head == 0xf6 ? TA_NULL : TA_BOOLEAN, head == 0xf5);
        ++input->data;
        --input->length;
        return TA_TINYSCRIPT_OK;
    }
    if (head == 0xf9 || head == 0xfa) {
        unsigned n = head == 0xf9 ? 2 : 4;
        if (input->length <= n) return TA_TINYSCRIPT_INVALID;
        uint32_t bits = 0;
        for (unsigned i = 0; i < n; ++i) bits = (bits << 8) | input->data[1 + i];
        input->data += n + 1;
        input->length -= n + 1;
        double number;
        if (n == 4) number = ta_promote_f32(bits);
        else {
            unsigned exp = (bits >> 10) & 31, fraction = bits & 1023;
            if (!exp) number = fraction * 0x1p-24;
            else if (exp == 31) number = fraction ? ta_binary64_nan() : ta_binary64_infinity();
            else number = ta_promote_f32(((exp + 112) << 23) | (fraction << 13));
            if (bits & 0x8000) number = -number;
        }
        *value = ta_pack_value(TA_NUMBER, number);
        return TA_TINYSCRIPT_OK;
    }
    ta_wire_value scalar;
    if (head != TA_CBOR_FLOAT64 && major != TA_CBOR_TAG) return TA_TINYSCRIPT_UNSUPPORTED;
    if (!ta_wire_value_read(input, &scalar)) return TA_TINYSCRIPT_INVALID;
    if (scalar.kind == TA_WIRE_NUMBER) *value = ta_pack_value(TA_NUMBER, scalar.number);
    else {
        if (!ta_managed_store(state, ta_bigint_decode(&state->managed, scalar.bytes,
                scalar.kind == TA_WIRE_BIGINT_NEGATIVE ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))) return state->status;
        *value = ta_pack_value(TA_BIGINT, ta_pop(state));
    }
    return TA_TINYSCRIPT_OK;
}

typedef struct ta_data_input_frame {
    struct ta_data_input_frame *parent;
    size_t mark;
    uint32_t remaining;
    ta_binary64 container;
    ta_map_pair field;
} ta_data_input_frame;

static ta_tinyscript_status ta_cbor_tree(ta_tinyscript_invocation *state, ta_bytes input, ta_arena scratch, ta_binary64 *value)
{
    ta_data_input_frame *frame = NULL;
    for (;;) {
        if (frame && ta_tag_kind(frame->container.bits) == TA_RECORD) {
            ta_binary64 key;
            ta_tinyscript_status status = ta_cbor_text_value(state, &input, &key);
            if (status != TA_TINYSCRIPT_OK) return status;
            if (!ta_property_key(state, key, &frame->field.key)) return state->status;
            ta_record *r = ta_record_at(state, ta_unpack_scalar(frame->container));
            if (ta_record_own(r, &frame->field.key, &frame->field.value)) return TA_TINYSCRIPT_INVALID;
        }
        if (!input.length) return TA_TINYSCRIPT_INVALID;
        uint8_t major = input.data[0] >> 5;
        if (major == TA_CBOR_MAP || major == TA_CBOR_ARRAY) {
            uint64_t n;
            if (!ta_cbor_read_head(&input, major, &n) || n > input.length / (major == TA_CBOR_MAP ? 2 : 1))
                return TA_TINYSCRIPT_INVALID;
            if (n > UINT32_MAX) return TA_TINYSCRIPT_LIMIT;
            if (major == TA_CBOR_MAP ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_LITERAL) :
                                      !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return state->status;
            *value = ta_pack_value(major == TA_CBOR_MAP ? TA_RECORD : TA_ARRAY, ta_pop(state));
            if (n) {
                size_t mark = scratch.used;
                ta_data_input_frame *next = ta_allocate(&scratch, sizeof *next, _Alignof(ta_data_input_frame));
                if (!next) return TA_TINYSCRIPT_LIMIT;
                *next = (ta_data_input_frame){.parent = frame, .mark = mark, .remaining = (uint32_t)n, .container = *value};
                frame = next;
                continue;
            }
        } else {
            ta_tinyscript_status status = ta_cbor_scalar(state, &input, value);
            if (status != TA_TINYSCRIPT_OK) return status;
        }
        while (frame) {
            double ref = ta_unpack_scalar(frame->container);
            if (ta_tag_kind(frame->container.bits) == TA_RECORD) {
                frame->field.value = value->bits;
                if (!ta_record_put(ta_record_at(state, ref), &frame->field, &state->managed)) return TA_TINYSCRIPT_LIMIT;
            } else {
                if (!ta_push(state, ref) || !ta_push_slot(state, *value) ||
                    !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return state->status;
                --state->value_count;
            }
            if (--frame->remaining) break;
            *value = frame->container;
            scratch.used = frame->mark;
            frame = frame->parent;
        }
        if (!frame) return input.length ? TA_TINYSCRIPT_INVALID : TA_TINYSCRIPT_OK;
    }
}

/* Reused handles retain their old free-list links until the slot commits.
 * A short buffer or malformed nested value can therefore unwind every new
 * allocation without tracing the heap or touching existing guest objects. */
static ta_tinyscript_status ta_import_cbor(ta_tinyscript_invocation *realm, ta_bytes message, ta_buffer scratch,
                                           ta_binary64 *value)
{
    ta_arena saved = realm->managed;
    ta_record *root = realm->root;
    uint32_t count = realm->object_count, free_head = realm->free_head, previous = realm->status;
    uint32_t base = realm->value_count;
    realm->importing_data = true;
    uint8_t empty;
    ta_arena frames = {scratch.data ? scratch.data : &empty, scratch.capacity, 0};
    ta_tinyscript_status status = ta_cbor_tree(realm, message, frames, value);
    realm->importing_data = false;
    for (uint32_t id = free_head; id != realm->free_head;) {
        ta_object *item = realm->objects - id;
        uint32_t next = item->kept_next;
        item->kept_next = 0;
        if (status != TA_TINYSCRIPT_OK) *item = (ta_object){.kind = TA_OBJECT_FREE, .value.next_free = next};
        id = next;
    }
    if (status != TA_TINYSCRIPT_OK) {
        realm->managed = saved;
        realm->object_count = count;
        realm->free_head = free_head;
        realm->root = root;
    }
    realm->value_count = base;
    realm->status = previous;
    return status;
}

ta_tinyscript_status ta_tinyscript_write_cbor_slot(ta_tinyscript_invocation *realm,
                                                  const ta_tinyscript_cbor_write *request)
{
    if (!request) return TA_TINYSCRIPT_INVALID;
    uint32_t slot = request->slot;
    ta_bytes message = request->message;
    ta_buffer scratch = request->scratch;
    if (!ta_between_calls(realm) || slot >= realm->slot_count || !message.length || !message.data ||
        (scratch.capacity && !scratch.data)) return TA_TINYSCRIPT_INVALID;
    ta_binary64 value;
    ta_tinyscript_status status = ta_import_cbor(realm, message, scratch, &value);
    if (status == TA_TINYSCRIPT_OK) realm->slots[slot] = value;
    return status;
}

static ta_tinyscript_status ta_cbor_write_text(ta_writer *out, ta_bytes units)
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

static ta_tinyscript_status ta_cbor_write_scalar(ta_tinyscript_invocation *state, ta_writer *out, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    double scalar = ta_unpack_scalar(value);
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, scalar, &text)) return TA_TINYSCRIPT_INVALID;
        return ta_cbor_write_text(out, text.units);
    }
    if (kind == TA_BOOLEAN) ta_write_byte(out, scalar != 0 ? 0xf5 : 0xf4);
    else if (kind == TA_VOID || kind == TA_NULL) ta_write_byte(out, kind == TA_VOID ? 0xf7 : 0xf6);
    else if (kind == TA_NUMBER) {
        if (scalar >= -9007199254740991.0 && scalar <= 9007199254740991.0 &&
            (double)(int64_t)scalar == scalar && value.bits != (UINT64_C(1) << 63)) {
            ta_cbor_head(out, scalar < 0 ? TA_CBOR_NEGATIVE : TA_CBOR_UNSIGNED, (uint64_t)(scalar < 0 ? -1.0 - scalar : scalar));
        } else ta_wire_value_write(out, &(ta_wire_value){.kind = TA_WIRE_NUMBER, .number = scalar}, NULL);
    } else if (kind == TA_BIGINT) {
        const ta_bigint *integer = ta_bigint_at(state, scalar);
        uint8_t bytes[TA_BIGINT_BYTES];
        ta_buffer buf = {bytes, sizeof bytes, 0};
        if (!integer || !ta_bigint_encode(integer, &buf, integer->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))
            return TA_TINYSCRIPT_INVALID;
        ta_wire_value_write(out, &(ta_wire_value){.kind = integer->negative ? TA_WIRE_BIGINT_NEGATIVE : TA_WIRE_BIGINT_POSITIVE,
                                                  .bytes = {bytes, buf.length}}, NULL);
    } else return TA_TINYSCRIPT_UNSUPPORTED;
    return out->failed ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

typedef struct ta_data_output_frame {
    struct ta_data_output_frame *parent;
    size_t mark;
    ta_own_source fields;
    const ta_array *array;
    uint32_t handle, index, slots;
} ta_data_output_frame;

static ta_tinyscript_status ta_export_cbor(ta_tinyscript_invocation *realm, ta_binary64 value,
                                           ta_buffer *output, ta_buffer scratch)
{
    uint8_t empty;
    ta_arena frames = {scratch.data ? scratch.data : &empty, scratch.capacity, 0};
    ta_buffer encoded = *output;
    ta_writer writer = {&encoded, false};
    ta_data_output_frame *frame = NULL;
    uint8_t *active = NULL;
    for (;;) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_RECORD || kind == TA_ARRAY) {
            uint32_t id = (uint32_t)ta_unpack_scalar(value);
            if (!active) {
                size_t bytes = (size_t)realm->object_count / 8 + 1;
                active = ta_allocate(&frames, bytes, 1);
                if (!active) return TA_TINYSCRIPT_LIMIT;
                ta_zero(active, bytes);
            }
            uint8_t bit = (uint8_t)(1u << (id % 8));
            if (active[id / 8] & bit) return TA_TINYSCRIPT_UNSUPPORTED;
            active[id / 8] |= bit;
            size_t mark = frames.used;
            ta_data_output_frame *next = ta_allocate(&frames, sizeof *next, _Alignof(ta_data_output_frame));
            if (!next) return TA_TINYSCRIPT_LIMIT;
            *next = (ta_data_output_frame){.parent = frame, .mark = mark, .handle = id};
            frame = next;
            if (kind == TA_ARRAY) {
                frame->array = ta_array_at(realm, id);
                if (!frame->array) return TA_TINYSCRIPT_INVALID;
                frame->slots = frame->array->length;
                ta_cbor_head(&writer, TA_CBOR_ARRAY, frame->slots);
            } else {
                if (!ta_own_source_for(realm, value, &frame->fields)) return TA_TINYSCRIPT_INVALID;
                frame->slots = frame->fields.named + frame->fields.slots;
                uint32_t count = 0;
                for (uint32_t i = 0; i < frame->slots; ++i) {
                    ta_map_pair p = ta_own_slot(&frame->fields, i);
                    if (p.key.hidden || !p.key.type) continue;
                    if (p.key.type == TA_SYMBOL) return TA_TINYSCRIPT_UNSUPPORTED;
                    ++count;
                }
                ta_cbor_head(&writer, TA_CBOR_MAP, count);
            }
            if (writer.failed) return TA_TINYSCRIPT_LIMIT;
        } else {
            ta_tinyscript_status status = ta_cbor_write_scalar(realm, &writer, value);
            if (status != TA_TINYSCRIPT_OK) return status;
        }
        while (frame) {
            if (frame->index == frame->slots) {
                active[frame->handle / 8] &= (uint8_t)~(1u << (frame->handle % 8));
                frames.used = frame->mark;
                frame = frame->parent;
                continue;
            }
            uint32_t i = frame->index++;
            if (frame->array) {
                ta_key key = ta_index_key(i);
                value = ta_pack_value(TA_VOID, 0);
                ta_map_get(&frame->array->elements, &key, &value.bits);
            } else {
                ta_map_pair p = ta_own_slot(&frame->fields, i);
                if (!p.key.type || p.key.hidden) continue;
                if (p.key.type == TA_NUMBER) {
                    uint8_t digits[32];
                    size_t n = ta_number_ascii(p.key.value, digits);
                    ta_cbor_head(&writer, TA_CBOR_TEXT, n);
                    ta_write(&writer, (ta_bytes){digits, n});
                    if (writer.failed) return TA_TINYSCRIPT_LIMIT;
                } else {
                    ta_tinyscript_status status = ta_cbor_write_scalar(realm, &writer, ta_pack_value(TA_STRING, p.key.value));
                    if (status != TA_TINYSCRIPT_OK) return status;
                }
                value.bits = p.value;
            }
            break;
        }
        if (!frame) break;
    }
    output->length = encoded.length;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_read_cbor_slot(ta_tinyscript_invocation *realm,
                                                 const ta_tinyscript_cbor_read *request, ta_buffer *output)
{
    if (!request) return TA_TINYSCRIPT_INVALID;
    uint32_t slot = request->slot;
    ta_buffer scratch = request->scratch;
    if (!ta_between_calls(realm) || slot >= realm->slot_count || !output || (output->capacity && !output->data) ||
        (scratch.capacity && !scratch.data)) return TA_TINYSCRIPT_INVALID;
    ta_buffer packet = {output->data, output->capacity, 0};
    ta_tinyscript_status status = ta_export_cbor(realm, realm->slots[slot], &packet, scratch);
    if (status == TA_TINYSCRIPT_OK) output->length = packet.length;
    return status;
}

static bool ta_json_string_value(ta_tinyscript_invocation *state, const ta_json_token *token, ta_binary64 *value)
{
    size_t bytes = token->decoded_bytes;
    if (bytes <= 2) {
        uint8_t unit[2] = {0};
        ta_json_unescape(token, unit);
        double ref = INT32_MIN;
        if (bytes) ref += 1u + unit[0] + ((uint32_t)unit[1] << 8);
        *value = ta_pack_value(TA_STRING, ref);
        return true;
    }
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *units = ta_allocate(&state->managed, bytes, 1);
    if (!storage || !units) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_json_unescape(token, units);
    *storage = (ta_buffer){units, bytes, bytes};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, bytes}})) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

typedef struct ta_json_frame {
    struct ta_json_frame *previous;
    ta_binary64 container, key;
    bool object;
} ta_json_frame;

static bool ta_json_member(ta_tinyscript_invocation *state, ta_json_reader *reader, ta_json_frame *frame,
                           ta_json_token *token)
{
    if (!frame->object) return true;
    if (token->kind != TA_JSON_TEXT) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    if (!ta_json_string_value(state, token, &frame->key)) return false;
    if (ta_json_next(reader).kind != TA_JSON_COLON) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
    *token = ta_json_next(reader);
    return true;
}

/* JSON containers are built directly in the guest heap. Frames are reused
 * across siblings, so scratch space depends on nesting depth. */
static bool ta_parse_json(ta_tinyscript_invocation *state)
{
    ta_binary64 reviver = state->values[--state->value_count], source = state->values[--state->value_count];
    if (ta_tag_kind(source.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
    if (!ta_value_string(state, source)) return false;
    ta_string_view text;
    if (!ta_string_view_at(state, ta_pop(state), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_json_reader reader = {text.units, 0};
    ta_json_token token = ta_json_next(&reader);
    ta_json_frame *frame = NULL, *spare = NULL;
    ta_binary64 value;
    for (;;) {
        switch (token.kind) {
            case TA_JSON_TEXT:
                if (!ta_json_string_value(state, &token, &value)) return false;
                break;
            case TA_JSON_NUMBER:
                if (!ta_parse_number(token.text, TA_NUMBER_STRING, &value.number)) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
                break;
            case TA_JSON_TRUE: case TA_JSON_FALSE: value = ta_pack_value(TA_BOOLEAN, token.kind == TA_JSON_TRUE); break;
            case TA_JSON_NULL: value = ta_pack_value(TA_NULL, 0); break;
            case TA_JSON_OBJECT: case TA_JSON_ARRAY: {
                bool object = token.kind == TA_JSON_OBJECT;
                if (object ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_LITERAL) :
                             !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
                value = ta_pack_value(object ? TA_RECORD : TA_ARRAY, ta_pop(state));
                token = ta_json_next(&reader);
                if (token.kind == (object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY)) break;
                ta_json_frame *next = spare;
                if (next) spare = next->previous;
                else next = ta_allocate(&state->managed, sizeof *next, _Alignof(ta_json_frame));
                if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                *next = (ta_json_frame){.previous = frame, .container = value, .object = object};
                frame = next;
                if (!ta_json_member(state, &reader, frame, &token)) return false;
                continue;
            }
            default: return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
        }
        while (frame) {
            double ref = ta_unpack_scalar(frame->container);
            if (!ta_push(state, ref)) return false;
            if (frame->object && !ta_push_slot(state, frame->key)) return false;
            if (!ta_push_slot(state, value)) return false;
            if (frame->object ? !ta_literal_operation(state, TA_INTRINSIC_OBJECT_DEFINE) :
                                !ta_array_instruction(state, TA_INTRINSIC_ARRAY_APPEND)) return false;
            --state->value_count;
            token = ta_json_next(&reader);
            if (token.kind == TA_JSON_COMMA) {
                token = ta_json_next(&reader);
                if (!ta_json_member(state, &reader, frame, &token)) return false;
                break;
            }
            if (token.kind != (frame->object ? TA_JSON_CLOSE_OBJECT : TA_JSON_CLOSE_ARRAY))
                return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            value = frame->container;
            ta_json_frame *finished = frame;
            frame = finished->previous;
            finished->previous = spare;
            spare = finished;
        }
        if (!frame) {
            if (ta_json_next(&reader).kind != TA_JSON_END) return ta_language_error(state, TA_ERROR_SYNTAXERROR, "Invalid JSON text");
            uint8_t kind = ta_tag_kind(reviver.bits);
            if (kind == TA_FUNCTION || kind == TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
            return ta_push_slot(state, value);
        }
    }
}

typedef struct { ta_own_source own; ta_property_order order; } ta_json_object_members;

typedef struct ta_json_container {
    struct ta_json_container *previous;
    const ta_array *array;
    const ta_record *record;
    ta_json_object_members *members;
    uint32_t handle, index, length;
    bool wrote;
} ta_json_container;

static bool ta_json_omitted(uint8_t kind)
{
    return kind == TA_VOID || kind == TA_FUNCTION || kind == TA_NATIVE || kind == TA_SYMBOL;
}

static bool ta_json_indent(ta_json_output *out, ta_bytes gap, uint32_t depth)
{
    if (!gap.length) return true;
    if (!ta_json_ascii(out, ta_text("\n"))) return false;
    for (uint32_t i = 0; i < depth; ++i)
        if (!ta_json_units(out, gap)) return false;
    return true;
}

/* Array replacers supply the property list for every object. Array holes
 * have no value in our array prototype and cannot name a property. */
static bool ta_json_property_list(ta_tinyscript_invocation *state, ta_binary64 replacer, ta_ordered_table *keys)
{
    ta_own_source own = {0};
    ta_property_order order;
    if (!ta_own_source_for(state, replacer, &own)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_order_properties(state, &own, TA_INTRINSIC_OBJECT_KEYS, &order)) return false;
    for (uint32_t i = 0; i < order.count; ++i) {
        ta_map_pair p = ta_ordered_own_slot(&own, &order, i);
        if (ta_own_group(&p.key, TA_INTRINSIC_OBJECT_KEYS) != TA_INDEX_KEY) break;
        uint8_t kind = ta_tag_kind(p.value);
        const ta_binary64 *box = ta_boxed_primitive(state, (ta_binary64){.bits = p.value});
        if (kind != TA_NUMBER && kind != TA_STRING && !(box && (ta_tag_kind(box->bits) == TA_NUMBER || ta_tag_kind(box->bits) == TA_STRING))) continue;
        ta_key key;
        if (!ta_property_key(state, (ta_binary64){.bits = p.value}, &key)) return false;
        if (!ta_set_add(keys, &key, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    return true;
}

static bool ta_json_primitive(ta_tinyscript_invocation *state, ta_json_output *out, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    bool ok;
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(value), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ok = ta_json_quote(out, text.units);
    } else if (kind == TA_NUMBER && (value.bits >> 52 & 0x7ffu) != 0x7ffu) {
        uint8_t digits[32];
        size_t length = ta_number_ascii(value.number, digits);
        ok = ta_json_ascii(out, (ta_bytes){digits, length});
    } else if (kind == TA_BOOLEAN) {
        ok = ta_json_ascii(out, ta_text(ta_unpack_scalar(value) != 0 ? "true" : "false"));
    } else if (kind == TA_NULL || kind == TA_NUMBER || ta_json_omitted(kind)) {
        ok = ta_json_ascii(out, ta_text("null"));
    } else if (kind == TA_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a BigInt to JSON");
    else return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ok || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_json_open_container(ta_tinyscript_invocation *state, ta_json_container *frame, ta_binary64 value,
                                   const ta_ordered_table *keys)
{
    static const uint8_t name[] = "t\0o\0J\0S\0O\0N";
    const ta_key hook = {.type = TA_STRING, .tail = {name, sizeof name}};
    uint64_t method = ta_tag_prefix(TA_VOID);
    double ref = ta_unpack_scalar(value);
    if (ta_tag_kind(value.bits) == TA_ARRAY) {
        frame->array = ta_array_at(state, ref);
        if (!frame->array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        frame->length = frame->array->length;
        if (frame->length > (state->managed.capacity - state->managed.used) / 2 + 1)
            return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_array_lookup(state, frame->array, &hook, &method);
    } else {
        frame->record = ta_tag_kind(value.bits) == TA_RECORD ? ta_record_at(state, ref) : NULL;
        if (frame->record) ta_record_lookup(state, frame->record, &hook, &method);
        if (!frame->members) frame->members = ta_allocate(&state->managed, sizeof *frame->members, _Alignof(ta_json_object_members));
        if (!frame->members) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        *frame->members = (ta_json_object_members){0};
        if (!ta_own_source_for(state, value, &frame->members->own)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (keys) frame->length = keys->size;
        else {
            if (!ta_order_properties(state, &frame->members->own, TA_INTRINSIC_OBJECT_KEYS, &frame->members->order)) return false;
            frame->length = frame->members->order.count;
        }
    }
    uint8_t kind = ta_tag_kind(method);
    if (kind == TA_NATIVE || kind == TA_FUNCTION) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    if (!(ref >= 1 && ref <= state->object_count)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    frame->handle = (uint32_t)ref;
    return true;
}

static ta_map_pair ta_json_select(const ta_tinyscript_invocation *state, const ta_json_container *frame, const ta_ordered_table *keys, uint32_t i)
{
    if (!keys) return ta_ordered_own_slot(&frame->members->own, &frame->members->order, i);
    ta_map_pair p = {.key = keys->entries[i].key, .value = ta_tag_prefix(TA_VOID)};
    if (frame->record) {
        ta_record_lookup(state, frame->record, &p.key, &p.value);
        if (p.value == ta_tag_prefix(0)) p.value = frame->record->prototype.bits;
    } else {
        for (uint32_t j = 0; j < frame->members->own.named; ++j) {
            ta_map_pair field = frame->members->own.fixed[j];
            unsigned name = (unsigned)(field.key.value - (double)TA_FIELD_LENGTH);
            if (p.key.type == TA_STRING && name < sizeof ta_field_names / sizeof ta_field_names[0] &&
                ta_equal(p.key.tail, (ta_bytes){ta_field_names[name].units, ta_field_names[name].length})) {
                p.value = field.value;
                break;
            }
        }
    }
    return p;
}

static bool ta_json_key_text(ta_tinyscript_invocation *state, ta_json_output *out, const ta_key *key)
{
    if (key->type == TA_NUMBER) {
        uint8_t digits[32];
        size_t n = ta_number_ascii(key->value, digits);
        if (ta_json_ascii(out, ta_text("\"")) && ta_json_ascii(out, (ta_bytes){digits, n}) &&
            ta_json_ascii(out, ta_text("\""))) return true;
    } else {
        ta_string_view text;
        if (!ta_string_view_at(state, key->value, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_json_quote(out, text.units)) return true;
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static bool ta_stringify_json(ta_tinyscript_invocation *state)
{
    ta_binary64 space = state->values[--state->value_count], replacer = state->values[--state->value_count];
    ta_binary64 value = state->values[--state->value_count];
    uint8_t replace_kind = ta_tag_kind(replacer.bits);
    if (replace_kind == TA_FUNCTION || replace_kind == TA_NATIVE) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    ta_ordered_table list = {0};
    const ta_ordered_table *keys = replace_kind == TA_ARRAY ? &list : NULL;
    if (keys && !ta_json_property_list(state, replacer, &list)) return false;
    if (ta_json_omitted(ta_tag_kind(value.bits))) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    static const uint8_t spaces[] = " \0 \0 \0 \0 \0 \0 \0 \0 \0 ";
    const ta_binary64 *boxed_space = ta_boxed_primitive(state, space);
    if (boxed_space && ta_tag_kind(boxed_space->bits) == TA_NUMBER) {
        double n;
        if (!ta_require_number(state, space, &n)) return false;
        space = ta_pack_value(TA_NUMBER, n);
    } else if (boxed_space && ta_tag_kind(boxed_space->bits) == TA_STRING) {
        if (!ta_value_string(state, space)) return false;
        space = ta_pack_value(TA_STRING, ta_pop(state));
    }
    ta_string_view indent = {0};
    if (ta_tag_kind(space.bits) == TA_NUMBER) {
        double n = space.number;
        indent.units = (ta_bytes){spaces, !(n > 0) ? 0u : (n >= 10 ? 10u : (size_t)n) * 2};
    } else if (ta_tag_kind(space.bits) == TA_STRING) {
        if (!ta_string_view_at(state, ta_unpack_scalar(space), &indent)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (indent.units.length > 20) indent.units.length = 20;
    }
    ta_json_output out = {.arena = &state->managed};
    ta_json_container *frame = NULL, *spare = NULL;
    uint32_t depth = 0;
    uint8_t *active = NULL;
    for (;;) {
        const ta_binary64 *boxed = ta_boxed_primitive(state, value);
        if (boxed && ta_tag_kind(boxed->bits) == TA_NUMBER) {
            double n;
            if (!ta_require_number(state, value, &n)) return false;
            value = ta_pack_value(TA_NUMBER, n);
        } else if (boxed && ta_tag_kind(boxed->bits) == TA_STRING) {
            if (!ta_value_string(state, value)) return false;
            value = ta_pack_value(TA_STRING, ta_pop(state));
        } else if (boxed && (ta_tag_kind(boxed->bits) == TA_BOOLEAN || ta_tag_kind(boxed->bits) == TA_BIGINT)) value = *boxed;
        uint8_t kind = ta_tag_kind(value.bits);
        if (ta_object_type(kind) && !ta_json_omitted(kind)) {
            ta_json_container *next = spare;
            ta_json_object_members *members = next ? next->members : NULL;
            if (next) spare = next->previous;
            else next = ta_allocate(&state->managed, sizeof *next, _Alignof(ta_json_container));
            if (!next) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            *next = (ta_json_container){.previous = frame, .members = members};
            if (!ta_json_open_container(state, next, value, keys)) return false;
            if (!active) {
                size_t bytes = (size_t)state->object_count / 8 + 1;
                active = ta_allocate(&state->managed, bytes, 1);
                if (!active) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                ta_zero(active, bytes);
            }
            uint8_t bit = (uint8_t)(1u << (next->handle % 8));
            if (active[next->handle / 8] & bit) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a circular structure");
            active[next->handle / 8] |= bit;
            frame = next;
            ++depth;
            if (!ta_json_ascii(&out, ta_text(frame->array ? "[" : "{"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else if (!ta_json_primitive(state, &out, value)) return false;
        while (frame) {
            if (frame->index == frame->length) {
                --depth;
                if ((frame->wrote && !ta_json_indent(&out, indent.units, depth)) ||
                    !ta_json_ascii(&out, ta_text(frame->array ? "]" : "}"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
                active[frame->handle / 8] &= (uint8_t)~(1u << (frame->handle % 8));
                ta_json_container *finished = frame;
                frame = frame->previous;
                finished->previous = spare;
                spare = finished;
                continue;
            }
            uint32_t i = frame->index++;
            ta_map_pair field = {0};
            if (frame->array) value.bits = ta_array_element(state, frame->array, i);
            else {
                field = ta_json_select(state, frame, keys, i);
                value.bits = field.value;
                if (ta_json_omitted(ta_tag_kind(value.bits))) continue;
            }
            if ((frame->wrote && !ta_json_ascii(&out, ta_text(","))) || !ta_json_indent(&out, indent.units, depth))
                return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            frame->wrote = true;
            if (!frame->array) {
                if (!ta_json_key_text(state, &out, &field.key)) return false;
                if (!ta_json_ascii(&out, ta_text(indent.units.length ? ": " : ":"))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            }
            break;
        }
        if (!frame) break;
    }
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *storage = out.text;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, storage->length}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

static bool ta_record_operation(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    ta_binary64 arg = state->values[--state->value_count];
    if (intrinsic == TA_INTRINSIC_OBJECT_PROTOTYPE) {
        if (ta_tag_kind(arg.bits) == TA_SYMBOL || ta_tag_kind(arg.bits) == TA_BOOLEAN || ta_tag_kind(arg.bits) == TA_NUMBER || ta_tag_kind(arg.bits) == TA_BIGINT || ta_tag_kind(arg.bits) == TA_STRING)
            return ta_get_primitive_prototype(state, ta_tag_kind(arg.bits)) && ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
        ta_binary64 parent;
        if (!ta_object_type(ta_tag_kind(arg.bits))) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
        return ta_parent_of(state, arg, &parent) && ta_push_slot(state, parent);
    }
    ta_binary64 first = state->values[--state->value_count];
    bool create = intrinsic == TA_INTRINSIC_OBJECT_CREATE;
    ta_binary64 parent = create ? first : arg;
    uint8_t kind = ta_tag_kind(parent.bits);
    if (kind != TA_NULL && kind != TA_RECORD && kind != TA_ARRAY && !ta_callable(parent))
        return ta_object_type(kind) ? ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED) :
            ta_language_error(state, TA_ERROR_TYPEERROR, "Prototype must be an object or null");
    if (create) {
        ta_binary64 canonical = parent;
        if (!ta_function_properties(state, &canonical) || !ta_new_record(state, NULL, NULL)) return false;
        ta_record_at(state, state->values[state->value_count - 1].number)->prototype = parent;
        if (arg.bits == ta_tag_prefix(TA_VOID)) return true;
        double id = ta_pop(state);
        return ta_begin_definitions(state, ta_pack_value(TA_RECORD, id), arg, (ta_binary64){.number = id});
    }
    uint8_t receiver = ta_tag_kind(first.bits);
    if (receiver == TA_NULL || receiver == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Expected an object");
    if (!ta_object_type(receiver)) return ta_push_slot(state, first);
    if (receiver != TA_RECORD && receiver != TA_ARRAY && !ta_callable(first)) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    return ta_change_parent(state, first, parent) && ta_push_slot(state, first);
}

static bool ta_value_predicate(ta_tinyscript_invocation *state)
{
    uint32_t predicate = (uint32_t)(int32_t)ta_pop(state);
    ta_binary64 value = state->values[--state->value_count];
    if (predicate >= sizeof ta_number_predicates / sizeof ta_number_predicates[0])
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_push(state, ta_number_predicate(value, predicate));
}

static bool ta_set_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_SET_NEW || intrinsic == TA_INTRINSIC_SET_FROM_SET || intrinsic == TA_INTRINSIC_SET_FROM_STRING)
        return ta_construct_table(state, intrinsic);
    ta_key key;
    if (intrinsic >= TA_INTRINSIC_SET_ADD_VALUE && intrinsic <= TA_INTRINSIC_SET_DELETE_VALUE) {
        ta_binary64 value = state->values[--state->value_count];
        key = (ta_key){.type = ta_tag_kind(value.bits), .value = ta_unpack_scalar(value)};
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        intrinsic = TA_INTRINSIC_SET_ADD + (intrinsic - TA_INTRINSIC_SET_ADD_VALUE);
    } else if (intrinsic >= TA_INTRINSIC_SET_ADD && intrinsic <= TA_INTRINSIC_SET_DELETE) {
        uint32_t type = (uint32_t)(int32_t)ta_pop(state);
        key = (ta_key){.type = (uint8_t)type, .value = ta_pop(state)};
        if (type > UINT8_MAX || !ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    double receiver = ta_pop(state);
    ta_ordered_table *set = ta_table_at(state, receiver, TA_SET);
    if (set == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    switch (intrinsic) {
        case TA_INTRINSIC_SET_ADD:
            if (!ta_set_add(set, &key, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return ta_push(state, receiver);
        case TA_INTRINSIC_SET_HAS: return ta_push(state, ta_set_has(set, &key));
        case TA_INTRINSIC_SET_DELETE: {
            int removed = ta_map_delete(set, &key, &state->managed);
            return removed < 0 ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_push(state, removed);
        }
        case TA_INTRINSIC_SET_SIZE: return ta_push(state, set->size);
        default: ta_set_clear(set); return true;
    }
}

static bool ta_map_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_MAP_NEW || intrinsic == TA_INTRINSIC_MAP_FROM_MAP)
        return ta_construct_table(state, intrinsic);
    ta_map_pair pair = {0};
    if (intrinsic == TA_INTRINSIC_MAP_SET) pair.value = state->values[--state->value_count].bits;
    if (intrinsic >= TA_INTRINSIC_MAP_SET && intrinsic <= TA_INTRINSIC_MAP_DELETE) {
        ta_binary64 word = state->values[--state->value_count];
        pair.key = (ta_key){.type = ta_tag_kind(word.bits), .value = ta_unpack_scalar(word)};
        if (!ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    double handle = ta_pop(state);
    ta_ordered_table *map = ta_table_at(state, handle, TA_MAP);
    if (map == NULL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    switch (intrinsic) {
        case TA_INTRINSIC_MAP_SIZE: return ta_push(state, map->size);
        case TA_INTRINSIC_MAP_CLEAR: ta_set_clear(map); return true;
        case TA_INTRINSIC_MAP_SET:
            if (!ta_map_put(map, &pair, &state->managed)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return ta_push(state, handle);
        case TA_INTRINSIC_MAP_GET: {
            uint64_t value = ta_tag_prefix(TA_VOID);
            ta_map_get(map, &pair.key, &value);
            return ta_push_slot(state, (ta_binary64){.bits = value});
        }
        case TA_INTRINSIC_MAP_HAS: return ta_push(state, ta_set_has(map, &pair.key));
        default: {
            int removed = ta_map_delete(map, &pair.key, &state->managed);
            return removed < 0 ? ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) : ta_push(state, removed);
        }
    }
}

/* Construction and successful dereference keep the target alive until the
 * embedder ends the JS job. Holding a target adds no heap allocation. */
static bool ta_weak_ref_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    bool make = intrinsic == TA_INTRINSIC_WEAK_REF_NEW;
    ta_binary64 target;
    if (make) {
        target = state->values[--state->value_count];
        ta_key key = {.type = ta_tag_kind(target.bits), .value = ta_unpack_scalar(target)};
        if (!ta_can_be_held_weakly(state, &key)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid WeakRef target");
        if (!ta_make_key(state, &key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    } else {
        const ta_object *ref = ta_object_at(state, ta_pop(state), TA_OBJECT_WEAK_REF);
        if (!ref) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        target.bits = ref->value.weak_target;
    }
    uint32_t id = ta_weak_id(ta_tag_kind(target.bits), (int32_t)(uint32_t)target.bits);
    if (id && !state->objects[-(ptrdiff_t)id].kept_next) {
        state->objects[-(ptrdiff_t)id].kept_next = state->kept_head ? state->kept_head : UINT32_MAX;
        state->kept_head = id;
    }
    return make ? ta_store_object(state, (ta_object){.kind = TA_OBJECT_WEAK_REF, .value.weak_target = target.bits}) :
        ta_push_slot(state, target);
}

static bool ta_weak_instruction(ta_tinyscript_invocation *state, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_NEW || intrinsic == TA_INTRINSIC_WEAK_SET_NEW) return ta_construct_table(state, intrinsic);
    bool map = intrinsic <= TA_INTRINSIC_WEAK_MAP_DELETE || intrinsic == TA_INTRINSIC_WEAK_MAP_CONSUME;
    bool insert = intrinsic == TA_INTRINSIC_WEAK_MAP_SET || intrinsic == TA_INTRINSIC_WEAK_SET_ADD;
    ta_map_pair pair = {0};
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_SET) pair.value = state->values[--state->value_count].bits;
    ta_binary64 arg = state->values[--state->value_count];
    double receiver = ta_pop(state);
    ta_ordered_table *table = ta_table_at(state, receiver, map ? TA_WEAK_MAP : TA_WEAK_SET);
    if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_CONSUME || intrinsic == TA_INTRINSIC_WEAK_SET_CONSUME)
        return ta_table_consume(state, table, arg);
    pair.key = (ta_key){.type = ta_tag_kind(arg.bits), .value = ta_unpack_scalar(arg)};
    bool eligible = ta_can_be_held_weakly(state, &pair.key);
    if (eligible && !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (insert) {
        if (!eligible) return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
        bool ok = map ? ta_map_put(table, &pair, &state->managed) : ta_set_add(table, &pair.key, &state->managed);
        return ok ? ta_push(state, receiver) : ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    }
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_GET) {
        uint64_t value = ta_tag_prefix(TA_VOID);
        if (eligible) ta_map_get(table, &pair.key, &value);
        return ta_push_slot(state, (ta_binary64){.bits = value});
    }
    if (!eligible) return ta_push(state, 0);
    if (intrinsic == TA_INTRINSIC_WEAK_MAP_HAS || intrinsic == TA_INTRINSIC_WEAK_SET_HAS)
        return ta_push(state, ta_set_has(table, &pair.key));
    return ta_push(state, ta_set_delete(table, &pair.key));
}

/* Dynamic calls and compiled member calls use the same table operations.
 * Check the JavaScript receiver brand before consuming any handle. */
static bool ta_invoke_collection_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                                        ta_binary64 first, ta_binary64 second)
{
    uint8_t owner = ta_native_methods[id].owner;
    if (ta_tag_kind(receiver.bits) != owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    if (!ta_push(state, ta_unpack_scalar(receiver))) return false;
    unsigned arity = ta_native_methods[id].arity;
    if ((arity && !ta_push_slot(state, first)) || (arity == 2 && !ta_push_slot(state, second))) return false;
    uint32_t op = ta_native_methods[id].intrinsic;
    bool ok;
    if (owner == TA_MAP) ok = ta_map_instruction(state, op);
    else if (owner == TA_SET) {
        if (arity) op = TA_INTRINSIC_SET_ADD_VALUE + (op - TA_INTRINSIC_SET_ADD);
        ok = ta_set_instruction(state, op);
    } else if (owner == TA_WEAK_REF) ok = ta_weak_ref_instruction(state, op);
    else ok = ta_weak_instruction(state, op);
    uint8_t result = ta_native_methods[id].result;
    if (!ok || result == TA_DYNAMIC) return ok;
    return ta_push_slot(state, ta_pack_value(result, result == TA_VOID ? 0 : ta_pop(state)));
}

static ta_tinyscript_status ta_result_bytes(ta_bytes bytes, ta_buffer *storage, ta_tinyscript_value *value)
{
    storage->length = bytes.length;
    if (bytes.length > storage->capacity) return TA_TINYSCRIPT_LIMIT;
    ta_copy(storage->data, bytes.data, bytes.length);
    value->bytes = (ta_bytes){storage->data, bytes.length};
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_read_result(const ta_tinyscript_invocation *invocation,
                                              ta_tinyscript_buffer *storage,
                                              ta_tinyscript_value *value)
{
    if (invocation == NULL || (invocation->status != TA_TINYSCRIPT_DONE && invocation->status != TA_TINYSCRIPT_THROWN && invocation->status != TA_TINYSCRIPT_SUSPENDED) || value == NULL ||
        storage == NULL || (storage->capacity != 0 && storage->data == NULL)) return TA_TINYSCRIPT_INVALID;
    *value = (ta_tinyscript_value){0};
    storage->length = 0;
    if (!invocation->effect.has_result) return TA_TINYSCRIPT_OK;
    double result = invocation->effect.number;
    uint8_t kind = invocation->status == TA_TINYSCRIPT_SUSPENDED ? (ta_tagged_yield(invocation) ? TA_DYNAMIC : TA_NUMBER) : invocation->result_type;
    if (kind == TA_DYNAMIC) {
        ta_binary64 word = {.bits = invocation->result_bits};
        kind = ta_tag_kind(word.bits);
        result = ta_unpack_scalar(word);
        if (kind == TA_VOID)
            return result == 0 ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_TRAP;
    }
    if (ta_object_type(kind) || kind == TA_SYMBOL)
        return ta_identity_valid(invocation, kind, result) ? TA_TINYSCRIPT_UNSUPPORTED : TA_TINYSCRIPT_TRAP;
    switch (kind) {
        case TA_I64: {
            uint8_t bytes[8];
            for (unsigned i = 0; i < 8; ++i) bytes[i] = (uint8_t)(invocation->result_bits >> (8 * i));
            value->kind = TA_TINYSCRIPT_I64_VALUE;
            return ta_result_bytes((ta_bytes){bytes, sizeof bytes}, storage, value);
        }
        case TA_STRING: {
            ta_string_view view;
            if (!ta_string_view_at(invocation, result, &view)) return TA_TINYSCRIPT_TRAP;
            value->kind = TA_TINYSCRIPT_STRING_VALUE;
            return ta_result_bytes(view.units, storage, value);
        }
        case TA_BIGINT: {
            const ta_bigint *integer = ta_bigint_at(invocation, result);
            if (integer == NULL) return TA_TINYSCRIPT_TRAP;
            uint8_t digits[TA_BIGINT_BYTES];
            ta_buffer encoded = {digits, sizeof digits, 0};
            if (!ta_bigint_encode(integer, &encoded, integer->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE))
                return TA_TINYSCRIPT_LIMIT;
            value->kind = integer->negative ? TA_TINYSCRIPT_BIGINT_NEGATIVE_VALUE : TA_TINYSCRIPT_BIGINT_POSITIVE_VALUE;
            return ta_result_bytes((ta_bytes){digits, encoded.length}, storage, value);
        }
        case TA_NULL:
            if (result != 0) return TA_TINYSCRIPT_TRAP;
            value->kind = TA_TINYSCRIPT_NULL_VALUE;
            return TA_TINYSCRIPT_OK;
        case TA_BOOLEAN:
            if (invocation->module->scalar_abi) {
                if (result != 0 && result != 1) return TA_TINYSCRIPT_TRAP;
                value->kind = TA_TINYSCRIPT_BOOLEAN_VALUE;
                value->number = result;
                return TA_TINYSCRIPT_OK;
            }
            break;
        case TA_NUMBER: case TA_F32: break;
        default: return TA_TINYSCRIPT_TRAP;
    }
    value->kind = TA_TINYSCRIPT_NUMBER_VALUE;
    value->number = result;
    return TA_TINYSCRIPT_OK;
}

static bool ta_string_concat(ta_tinyscript_invocation *invocation, ta_string_view left, ta_bytes right)
{
    if (right.length > SIZE_MAX - left.units.length) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    size_t length = left.units.length + right.length;
    if (length / 2 > INT32_MAX) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    ta_buffer *storage = left.storage;
    /* Only the newest prefix may append to a backing buffer. Older aliases
     * retain their lengths, even if a different branch later appends to them. */
    if (storage == NULL || left.units.length != storage->length || length > storage->capacity) {
        ta_arena *arena = &invocation->managed;
        storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
        if (storage == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        size_t available = arena->capacity - arena->used;
        if (length > available) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        size_t capacity = length <= available / 2 ? length * 2 : length;
        uint8_t *bytes = ta_allocate(arena, capacity, 1);
        *storage = (ta_buffer){bytes, capacity, left.units.length};
        ta_copy(bytes, left.units.data, left.units.length);
    }
    ta_copy(storage->data + left.units.length, right.data, right.length);
    storage->length = length;
    return ta_store_object(invocation, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, length}});
}

static uint32_t ta_text_unit(ta_bytes text, size_t index)
{
    return text.data[index * 2] | ((uint32_t)text.data[index * 2 + 1] << 8);
}

static bool ta_require_number(ta_tinyscript_invocation *state, ta_binary64 value, double *out)
{
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_NUMBER) { *out = value.number; return true; }
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *out = ta_pop(state);
    return true;
}

/* Clamp before casting, including infinities and out-of-range Numbers.
 * A negative fraction between -1 and 0 truncates to index zero. */
static size_t ta_text_position(double number, size_t length, bool relative)
{
    if (number >= (double)length) return length;
    if (number >= 1) return (size_t)number;
    if (relative && number <= -1 && number > -(double)length) return length - (size_t)-number;
    return 0;
}

static bool ta_text_range(ta_tinyscript_invocation *state, double ref, const ta_string_view *view,
                          size_t first, size_t last)
{
    if (last <= first) return ta_push(state, INT32_MIN);
    if (!first && last == view->units.length / 2) return ta_push(state, ref);
    if (!first && view->storage)
        return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {view->storage, last * 2}});
    ta_tinyscript_value value = {.kind = TA_TINYSCRIPT_STRING_VALUE,
        .bytes = {view->units.data + first * 2, (last - first) * 2}};
    ta_tinyscript_status status = ta_import_concrete_value(state, TA_STRING, &value);
    return status == TA_TINYSCRIPT_OK || ta_runtime_error(state, status);
}

static bool ta_string_position_method(ta_tinyscript_invocation *state, uint32_t method)
{
    bool at = method == TA_INTRINSIC_STRING_AT;
    bool single = at || method == TA_INTRINSIC_STRING_CODE_POINT_AT;
    ta_binary64 end = single ? ta_pack_value(TA_VOID, 0) : state->values[--state->value_count];
    ta_binary64 start = state->values[--state->value_count];
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double position;
    if (!ta_require_number(state, start, &position)) return false;
    size_t length = view.units.length / 2;
    size_t first = ta_text_position(position, length, at || method == TA_INTRINSIC_STRING_SLICE);
    if (single) {
        if (first >= length || (at ? position <= -(double)length - 1 : position <= -1))
            return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
        size_t cursor = first * 2;
        uint32_t value = at ? ta_text_unit(view.units, first) : ta_next_codepoint(view.units, &cursor);
        return ta_push_slot(state, at ? ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + value) :
            ta_pack_value(TA_NUMBER, value));
    }
    size_t last = length;
    if (ta_tag_kind(end.bits) != TA_VOID) {
        if (!ta_require_number(state, end, &position)) return false;
        last = ta_text_position(position, length, method == TA_INTRINSIC_STRING_SLICE);
    }
    if (method == TA_INTRINSIC_STRING_SUBSTRING && first > last)
        return ta_text_range(state, ref, &view, last, first);
    return ta_text_range(state, ref, &view, first, last);
}

static bool ta_text_matches(ta_bytes haystack, size_t position, ta_bytes needle)
{
    return ta_equal((ta_bytes){haystack.data + position * 2, needle.length}, needle);
}

static bool ta_string_search(ta_tinyscript_invocation *state, uint32_t method)
{
    ta_binary64 offset = state->values[--state->value_count];
    ta_binary64 needle = state->values[--state->value_count];
    ta_string_view haystack, search;
    if (!ta_string_view_at(state, ta_pop(state), &haystack)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool numeric = method == TA_INTRINSIC_STRING_INDEX_OF || method == TA_INTRINSIC_STRING_LAST_INDEX_OF;
    if (!numeric && ta_tag_kind(needle.bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(needle));
        if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_key key = ta_protocol_key(TA_WELL_KNOWN_MATCH);
        uint64_t match;
        if (ta_record_lookup(state, record, &key, &match)) {
            if (!ta_push_slot(state, (ta_binary64){.bits = match}) ||
                !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            if (ta_pop(state) != 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
    }
    if (ta_tag_kind(needle.bits) == TA_SYMBOL) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_value_string(state, needle)) return false;
    if (!ta_string_view_at(state, ta_pop(state), &search)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t length = haystack.units.length / 2, width = search.units.length / 2;
    double number;
    if (!ta_require_number(state, offset, &number)) return false;
    bool reverse = method == TA_INTRINSIC_STRING_LAST_INDEX_OF;
    size_t pos = (reverse && number != number) ||
        (method == TA_INTRINSIC_STRING_ENDS_WITH && ta_tag_kind(offset.bits) == TA_VOID) ?
        length : ta_text_position(number, length, false);
    if (method == TA_INTRINSIC_STRING_ENDS_WITH)
        return ta_push(state, pos >= width && ta_text_matches(haystack.units, pos - width, search.units));
    if (method == TA_INTRINSIC_STRING_STARTS_WITH)
        return ta_push(state, width <= length - pos && ta_text_matches(haystack.units, pos, search.units));
    if (width <= length) {
        size_t limit = length - width;
        if (reverse && pos > limit) pos = limit;
        while (pos <= limit) {
            if (ta_text_matches(haystack.units, pos, search.units)) return ta_push(state, numeric ? (double)pos : 1);
            if (reverse && !pos) break;
            pos = reverse ? pos - 1 : pos + 1;
        }
    }
    return ta_push(state, numeric ? -1 : 0);
}

static bool ta_string_trim(ta_tinyscript_invocation *state, uint32_t method)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    size_t first = 0, last = view.units.length / 2;
    if (method != TA_INTRINSIC_STRING_TRIM_END)
        while (first < last && ta_js_space(ta_text_unit(view.units, first))) ++first;
    if (method != TA_INTRINSIC_STRING_TRIM_START)
        while (first < last && ta_js_space(ta_text_unit(view.units, last - 1))) --last;
    return ta_text_range(state, ref, &view, first, last);
}

static bool ta_string_well_formed(ta_tinyscript_invocation *state, bool repair)
{
    double ref = ta_pop(state);
    ta_string_view view;
    if (!ta_string_view_at(state, ref, &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_buffer *copy = NULL;
    size_t pos = 0;
    while (pos < view.units.length) {
        size_t begin = pos;
        uint32_t point = ta_next_codepoint(view.units, &pos);
        if (point < 0xd800 || point > 0xdfff) continue;
        if (!repair) return ta_push(state, 0);
        if (!copy) {
            if (view.units.length == 2) return ta_push(state, (double)INT32_MIN + 1 + 0xfffd);
            copy = ta_allocate(&state->managed, sizeof *copy, _Alignof(ta_buffer));
            uint8_t *units = ta_allocate(&state->managed, view.units.length, 1);
            if (!units || !copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            ta_copy(units, view.units.data, view.units.length);
            *copy = (ta_buffer){units, view.units.length, view.units.length};
        }
        copy->data[begin] = 0xfd;
        copy->data[begin + 1] = 0xff;
    }
    if (!copy) return ta_push(state, repair ? ref : 1);
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {copy, copy->length}});
}

typedef struct {
    ta_bytes pattern;
    size_t bytes;
    bool before;
} ta_text_fill;

/* The final length is known. Write the fixed part once and grow the filled
 * region from its own prefix, including a truncated final pattern. */
static bool ta_filled_string(ta_tinyscript_invocation *state, ta_bytes fixed, ta_text_fill fill)
{
    size_t length = fixed.length + fill.bytes;
    ta_buffer *storage = ta_allocate(&state->managed, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *output = ta_allocate(&state->managed, length, 1);
    if (!storage || !output) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_copy(output + (fill.before ? fill.bytes : 0), fixed.data, fixed.length);
    uint8_t *start = output + (fill.before ? 0 : fixed.length);
    size_t copied = fill.pattern.length < fill.bytes ? fill.pattern.length : fill.bytes;
    ta_copy(start, fill.pattern.data, copied);
    while (copied < fill.bytes) {
        size_t remaining = fill.bytes - copied;
        size_t chunk = remaining < copied ? remaining : copied;
        ta_copy(start + copied, start, chunk);
        copied += chunk;
    }
    *storage = (ta_buffer){output, length, length};
    return ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, length}});
}

static bool ta_string_repeat(ta_tinyscript_invocation *state)
{
    ta_binary64 argument = state->values[--state->value_count];
    double ref = ta_pop(state), count;
    ta_string_view text;
    if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_require_number(state, argument, &count)) return false;
    if (count <= -1 || count == ta_binary64_infinity())
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string repeat count");
    if (!(count >= 1) || !text.units.length) return ta_push(state, INT32_MIN);
    if (count < 2) return ta_push(state, ref);
    if (count >= (double)(INT32_MAX / (text.units.length / 2)) + 1)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string length");
    return ta_filled_string(state, (ta_bytes){0}, (ta_text_fill){text.units, (size_t)count * text.units.length, false});
}

static bool ta_string_pad(ta_tinyscript_invocation *state, bool before)
{
    ta_binary64 filler = state->values[--state->value_count], width = state->values[--state->value_count];
    double ref = ta_pop(state), target;
    ta_string_view text;
    if (!ta_string_view_at(state, ref, &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_require_number(state, width, &target)) return false;
    if (!(target >= (double)(text.units.length / 2) + 1)) return ta_push(state, ref);

    static const uint8_t space[] = {' ', 0};
    ta_string_view pattern = {.units = {space, sizeof space}};
    if (ta_tag_kind(filler.bits) != TA_VOID) {
        if (ta_tag_kind(filler.bits) == TA_SYMBOL)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot use a Symbol as string padding");
        if (!ta_value_string(state, filler)) return false;
        if (!ta_string_view_at(state, ta_pop(state), &pattern)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!pattern.units.length) return ta_push(state, ref);
    if (target >= (double)INT32_MAX + 1)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid string length");
    size_t fill = (size_t)target * 2 - text.units.length;
    return ta_filled_string(state, text.units, (ta_text_fill){pattern.units, fill, before});
}

static bool ta_string_character(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    double index = ta_pop(invocation);
    ta_string_view text;
    if (!ta_string_view_at(invocation, ta_pop(invocation), &text)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (index != index) index = 0;
    bool code = intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT;
    /* Truncate finite indices toward zero only after bounding the C cast. */
    if (index <= -1 || index >= (double)(text.units.length / 2) || text.units.length == 0)
        return ta_push(invocation, code ? ta_binary64_nan() : (double)INT32_MIN);
    size_t position = index < 0 ? 0 : (size_t)index * 2;
    uint32_t unit = text.units.data[position] | ((uint32_t)text.units.data[position + 1] << 8);
    return ta_push(invocation, code ? (double)unit : (double)INT32_MIN + 1 + unit);
}

static bool ta_apply_text_method(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_STRING_REPEAT) return ta_string_repeat(invocation);
    if (intrinsic == TA_INTRINSIC_STRING_PAD_START || intrinsic == TA_INTRINSIC_STRING_PAD_END)
        return ta_string_pad(invocation, intrinsic == TA_INTRINSIC_STRING_PAD_START);
    if (intrinsic >= TA_INTRINSIC_STRING_AT && intrinsic <= TA_INTRINSIC_STRING_SUBSTRING)
        return ta_string_position_method(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_STRING_INDEX_OF && intrinsic <= TA_INTRINSIC_STRING_ENDS_WITH)
        return ta_string_search(invocation, intrinsic);
    if (intrinsic >= TA_INTRINSIC_STRING_TRIM && intrinsic <= TA_INTRINSIC_STRING_TRIM_END)
        return ta_string_trim(invocation, intrinsic);
    if (intrinsic == TA_INTRINSIC_STRING_IS_WELL_FORMED || intrinsic == TA_INTRINSIC_STRING_TO_WELL_FORMED)
        return ta_string_well_formed(invocation, intrinsic == TA_INTRINSIC_STRING_TO_WELL_FORMED);
    if (intrinsic == TA_INTRINSIC_STRING_CHAR_AT || intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT)
        return ta_string_character(invocation, intrinsic);
    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
}

static bool ta_invoke_text_method(ta_tinyscript_invocation *state, uint32_t id, ta_binary64 receiver,
                                  ta_binary64 first, ta_binary64 second)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (id == TA_NATIVE_PROTO_STRING_TOSTRING || id == TA_NATIVE_PROTO_STRING_VALUEOF)
        return ta_primitive_receiver(state, receiver, TA_STRING, &receiver) && ta_push_slot(state, receiver);
    if (kind == TA_VOID || kind == TA_NULL || kind == TA_SYMBOL)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid receiver for string conversion");
    if (kind == TA_STRING) {
        if (!ta_push(state, ta_unpack_scalar(receiver))) return false;
    } else if (!ta_value_string(state, receiver)) return false;
    uint8_t intrinsic = ta_native_methods[id].intrinsic;
    unsigned signature = ta_intrinsics[intrinsic].type;
    unsigned inputs = ta_signatures[signature].count;
    if (inputs >= 2) {
        if (ta_signatures[signature].arguments[1] == TA_NUMBER) {
            double index;
            if (!ta_require_number(state, first, &index) || !ta_push(state, index)) return false;
        } else if (!ta_push_slot(state, first)) return false;
    }
    if (inputs >= 3 && !ta_push_slot(state, second)) return false;
    if (!ta_apply_text_method(state, intrinsic)) return false;
    uint8_t result = ta_native_methods[id].result;
    if (result == TA_DYNAMIC) return true;
    return ta_push_slot(state, ta_pack_value(result, ta_pop(state)));
}

static bool ta_string_operation(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    double right_ref = ta_pop(invocation);
    ta_string_view right;
    if (!ta_string_view_at(invocation, right_ref, &right)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_STRING_LENGTH) return ta_push(invocation, (double)(right.units.length / 2));
    double left_ref = ta_pop(invocation);
    ta_string_view left;
    if (!ta_string_view_at(invocation, left_ref, &left)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (intrinsic == TA_INTRINSIC_STRING_EQUAL)
        return ta_push(invocation, left_ref == right_ref || ta_equal(left.units, right.units));
    if (right.units.length == 0) return ta_push(invocation, left_ref);
    if (left.units.length == 0) return ta_push(invocation, right_ref);
    return ta_string_concat(invocation, left, right.units);
}

static bool ta_binary_primitive(ta_tinyscript_invocation *state, ta_binary64 *value, ta_primitive_hint hint)
{
    if (!ta_object_type(ta_tag_kind(value->bits))) return true;
    if (ta_tag_kind(value->bits) == TA_RECORD) {
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(*value));
        if (!ta_record_primitive(state, record, hint, value)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_tag_kind(value->bits) != TA_OBJECT_TAG_TEXT && ta_tag_kind(value->bits) != TA_ERROR_TEXT &&
            ta_tag_kind(value->bits) != TA_BOXED_PRIMITIVE_TEXT) return true;
    }
    if (!ta_value_string(state, *value)) return false;
    *value = ta_pack_value(TA_STRING, ta_pop(state));
    return true;
}

/* ToNumeric preserves a BigInt after ToPrimitive. Coerce in source order. */
static bool ta_to_numeric(ta_tinyscript_invocation *state, ta_binary64 *value)
{
    if (ta_tag_kind(value->bits) == TA_RECORD &&
        !ta_record_primitive(state, ta_record_at(state, ta_unpack_scalar(*value)), TA_HINT_NUMBER, value))
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (ta_tag_kind(value->bits) == TA_BIGINT || ta_tag_kind(value->bits) == TA_NUMBER) return true;
    if (!ta_push_slot(state, *value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
    *value = ta_pack_value(TA_NUMBER, ta_pop(state));
    return true;
}

static bool ta_bigint_width(ta_tinyscript_invocation *state, bool signed_result)
{
    ta_binary64 value = state->values[--state->value_count];
    ta_binary64 index = state->values[--state->value_count];
    if (!ta_to_numeric(state, &index)) return false;
    if (ta_tag_kind(index.bits) != TA_NUMBER)
        return ta_numeric_type_error(state, index, "BigInt width must convert to Number");
    if (index.number <= -1 || index.number > 9007199254740991.0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "BigInt width is outside the index range");
    uint64_t bits = index.number > 0 ? (uint64_t)index.number : 0;
    if (!ta_binary_primitive(state, &value, TA_HINT_NUMBER)) return false;
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert Number to BigInt");
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_BIGINT)) return false;
    double handle = ta_pop(state);
    const ta_bigint *integer = ta_bigint_at(state, handle);
    if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    const ta_bigint *result = ta_bigint_narrow(&state->managed, integer, bits, signed_result);
    return result == integer ? ta_push(state, handle) : ta_managed_store(state, result);
}

static bool ta_value_negate(ta_tinyscript_invocation *state)
{
    ta_binary64 value = state->values[--state->value_count];
    if (!ta_to_numeric(state, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_NUMBER) return ta_push_slot(state, ta_pack_value(TA_NUMBER, -value.number));
    if (!ta_push(state, ta_unpack_scalar(value)) || !ta_bigint_instruction(state, TA_INTRINSIC_BIGINT_NEGATE)) return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

static bool ta_value_update(ta_tinyscript_invocation *state)
{
    int32_t step = (int32_t)ta_pop(state);
    ta_binary64 value = state->values[--state->value_count];
    if (step < -1 || step > 1) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_to_numeric(state, &value)) return false;
    if (!step) return ta_push_slot(state, value);
    if (ta_tag_kind(value.bits) == TA_NUMBER)
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, value.number + step));
    const ta_bigint *old = ta_bigint_at(state, ta_unpack_scalar(value));
    if (!old) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint8_t bytes[64];
    ta_arena temporary = {.data = bytes, .capacity = sizeof bytes};
    ta_bigint *unit;
    if (ta_bigint_from_number(&temporary, step, &unit) != TA_TINYSCRIPT_OK ||
        !ta_managed_store(state, ta_bigint_calculate(&state->managed, (ta_bigint_operation){old, unit, TA_BIGINT_ADD})))
        return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

static int ta_compare_units(ta_bytes left, ta_bytes right)
{
    size_t common = left.length < right.length ? left.length : right.length;
    for (size_t i = 0; i < common; i += 2) {
        unsigned a = left.data[i] | ((unsigned)left.data[i + 1] << 8);
        unsigned b = right.data[i] | ((unsigned)right.data[i + 1] << 8);
        if (a != b) return a < b ? -1 : 1;
    }
    return (left.length > right.length) - (left.length < right.length);
}

enum { TA_UNORDERED = 2 };

/* Compare the exact integer to a string or binary64 without rounding the
 * BigInt to a double. Intermediate limbs never escape this comparison. */
static bool ta_compare_integer(ta_tinyscript_invocation *state, const ta_bigint *left, ta_binary64 right, int *order)
{
    *order = TA_UNORDERED;
    uint8_t kind = ta_tag_kind(right.bits);
    if (kind == TA_BIGINT) {
        const ta_bigint *b = ta_bigint_at(state, ta_unpack_scalar(right));
        if (!b) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *order = ta_bigint_compare(left, b);
        return true;
    }
    ta_bigint *b;
    ta_arena scratch = state->managed;
    ta_tinyscript_status status;
    int fraction = 0;
    if (kind == TA_STRING) {
        ta_string_view text;
        if (!ta_string_view_at(state, ta_unpack_scalar(right), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        status = ta_bigint_from_string(&scratch, text.units, &b);
        if (status == TA_TINYSCRIPT_TRAP) return true;
    } else {
        if (!ta_to_numeric(state, &right)) return false;
        double number = right.number;
        if (number != number) return true;
        if (((right.bits >> 52) & 2047u) == 2047u) {
            *order = number < 0 ? 1 : -1;
            return true;
        }
        double integral = number;
        if (number > -0x1p52 && number < 0x1p52) integral = (double)(int64_t)number;
        fraction = (integral > number) - (integral < number);
        status = ta_bigint_from_number(&scratch, integral, &b);
    }
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    *order = ta_bigint_compare(left, b);
    if (!*order) *order = fraction;
    return true;
}

static bool ta_loose_equal(ta_tinyscript_invocation *state)
{
    ta_binary64 b = state->values[--state->value_count], a = state->values[--state->value_count];
    for (;;) {
        uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits);
        if (left == right)
            return ta_push_slot(state, a) && ta_push_slot(state, b) && ta_value_test(state, TA_INTRINSIC_VALUE_EQUAL);
        bool a_nullish = left == TA_NULL || left == TA_VOID;
        bool b_nullish = right == TA_NULL || right == TA_VOID;
        if (a_nullish || b_nullish) return ta_push(state, a_nullish && b_nullish);
        if (left == TA_BOOLEAN || right == TA_BOOLEAN) {
            ta_binary64 *boolean = left == TA_BOOLEAN ? &a : &b;
            *boolean = (ta_binary64){.number = ta_unpack_scalar(*boolean)};
            continue;
        }
        if (ta_object_type(left) || ta_object_type(right)) {
            if (ta_object_type(left) && ta_object_type(right)) return ta_push(state, 0);
            if (!ta_binary_primitive(state, ta_object_type(left) ? &a : &b, TA_HINT_DEFAULT)) return false;
            continue;
        }
        if (left == TA_SYMBOL || right == TA_SYMBOL) return ta_push(state, 0);
        if (left == TA_BIGINT || right == TA_BIGINT) {
            const ta_bigint *integer = ta_bigint_at(state, ta_unpack_scalar(left == TA_BIGINT ? a : b));
            if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            int order;
            return ta_compare_integer(state, integer, left == TA_BIGINT ? b : a, &order) && ta_push(state, order == 0);
        }
        if (!ta_to_numeric(state, &a) || !ta_to_numeric(state, &b)) return false;
        return ta_push(state, a.number == b.number);
    }
}

static bool ta_value_relational(ta_tinyscript_invocation *state)
{
    int32_t op = (int32_t)ta_pop(state);
    ta_binary64 b = state->values[--state->value_count], a = state->values[--state->value_count];
    if (!ta_binary_primitive(state, &a, TA_HINT_NUMBER) || !ta_binary_primitive(state, &b, TA_HINT_NUMBER)) return false;
    uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits);
    int order;
    if (left == TA_STRING && right == TA_STRING) {
        ta_string_view x, y;
        if (!ta_string_view_at(state, ta_unpack_scalar(a), &x) || !ta_string_view_at(state, ta_unpack_scalar(b), &y))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        order = ta_compare_units(x.units, y.units);
    } else if (left == TA_BIGINT || right == TA_BIGINT) {
        bool reverse = left != TA_BIGINT;
        const ta_bigint *integer = ta_bigint_at(state, ta_unpack_scalar(reverse ? b : a));
        if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_compare_integer(state, integer, reverse ? a : b, &order)) return false;
        if (reverse && order != TA_UNORDERED) order = -order;
    } else {
        if (!ta_to_numeric(state, &a) || !ta_to_numeric(state, &b)) return false;
        order = a.number != a.number || b.number != b.number ? TA_UNORDERED :
            (a.number > b.number) - (a.number < b.number);
    }
    if (order == TA_UNORDERED) return ta_push(state, 0);
    switch (op) {
        case TA_OP_F64_LT: return ta_push(state, order < 0);
        case TA_OP_F64_LE: return ta_push(state, order <= 0);
        case TA_OP_F64_GT: return ta_push(state, order > 0);
        case TA_OP_F64_GE: return ta_push(state, order >= 0);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

static uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right);

/* ToUint32 truncates before reducing modulo 2^32. Extract the low bits
 * directly so non-finite and out-of-range Numbers never reach a C cast. */
static uint32_t ta_number_word(double number)
{
    uint64_t bits = (ta_binary64){.number = number}.bits;
    int exponent = (int)((bits >> 52) & 2047) - 1023;
    if (exponent < 0 || exponent >= 84) return 0;
    uint64_t mantissa = (bits & UINT64_C(0xfffffffffffff)) | (UINT64_C(1) << 52);
    uint32_t word = exponent < 52 ? (uint32_t)(mantissa >> (52 - exponent)) : (uint32_t)mantissa << (exponent - 52);
    return bits >> 63 ? 0u - word : word;
}

static bool ta_value_bits(ta_tinyscript_invocation *state, ta_binary64 left, ta_binary64 right, uint8_t opcode)
{
    bool complement = opcode == TA_BITWISE_NOT;
    if (ta_tag_kind(left.bits) == TA_BIGINT) {
        const ta_bigint *a = ta_bigint_at(state, ta_unpack_scalar(left));
        const ta_bigint *b = complement ? a : ta_bigint_at(state, ta_unpack_scalar(right));
        if (!a || !b) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (opcode == TA_OP_I32_SHR_U) return ta_language_error(state, TA_ERROR_TYPEERROR, "BigInt has no unsigned right shift");
        const ta_bigint *result = ta_bigint_bits(&state->managed, a, b, opcode);
        if (result == a) return ta_push_slot(state, left);
        if (!ta_managed_store(state, result)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    }
    uint32_t a = ta_number_word(left.number);
    uint32_t bits = complement ? ~a : ta_integer_binary(opcode, a, ta_number_word(right.number));
    double result = bits;
    if (opcode != TA_OP_I32_SHR_U && bits > INT32_MAX) result -= 4294967296.0;
    return ta_push(state, result);
}

static bool ta_value_arithmetic(ta_tinyscript_invocation *state)
{
    int32_t opcode = (int32_t)ta_pop(state);
    ta_binary64 right = state->values[--state->value_count], left = state->values[--state->value_count];
    bool bitwise = opcode >= TA_OP_I32_AND && opcode <= TA_OP_I32_SHR_U;
    uint32_t operation = 0;
    switch (opcode) {
        case TA_OP_F64_SUB: operation = TA_INTRINSIC_BIGINT_SUBTRACT; break;
        case TA_OP_F64_MUL: operation = TA_INTRINSIC_BIGINT_MULTIPLY; break;
        case TA_OP_F64_DIV: operation = TA_INTRINSIC_BIGINT_DIVIDE; break;
        case TA_NUMERIC_REMAINDER: operation = TA_INTRINSIC_BIGINT_REMAINDER; break;
        case TA_NUMERIC_POWER: operation = TA_INTRINSIC_BIGINT_POWER; break;
        default: if (!bitwise) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    if (!ta_to_numeric(state, &left) || !ta_to_numeric(state, &right)) return false;
    if (ta_tag_kind(left.bits) != ta_tag_kind(right.bits))
        return ta_numeric_type_error(state, ta_tag_kind(left.bits) == TA_BIGINT ? left : right, "Cannot mix BigInt and Number");
    if (bitwise) return ta_value_bits(state, left, right, (uint8_t)opcode);
    if (ta_tag_kind(left.bits) == TA_BIGINT) {
        if (!ta_push(state, ta_unpack_scalar(left)) || !ta_push(state, ta_unpack_scalar(right)) ||
            !ta_bigint_instruction(state, operation)) return false;
        return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
    }
    double result;
    switch (opcode) {
        case TA_OP_F64_SUB: result = left.number - right.number; break;
        case TA_OP_F64_MUL: result = left.number * right.number; break;
        case TA_OP_F64_DIV: result = left.number / right.number; break;
        case TA_NUMERIC_POWER: result = ta_number_power(left.number, right.number); break;
        default: result = ta_number_remainder(left.number, right.number); break;
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
}

static bool ta_value_add(ta_tinyscript_invocation *state)
{
    ta_binary64 b = state->values[--state->value_count], a = state->values[--state->value_count];
    if (!ta_binary_primitive(state, &a, TA_HINT_DEFAULT) || !ta_binary_primitive(state, &b, TA_HINT_DEFAULT)) return false;
    uint8_t left = ta_tag_kind(a.bits), right = ta_tag_kind(b.bits), kind;
    if (left == TA_SYMBOL || right == TA_SYMBOL)
        return ta_numeric_type_error(state, left == TA_SYMBOL ? a : b, "Cannot add a Symbol");
    if (left == TA_STRING || right == TA_STRING) {
        if (!ta_value_string(state, a) || !ta_value_string(state, b) ||
            !ta_string_operation(state, TA_INTRINSIC_STRING_CONCAT)) return false;
        kind = TA_STRING;
    } else if (left == TA_BIGINT || right == TA_BIGINT) {
        if (left != right) return ta_numeric_type_error(state, left == TA_BIGINT ? a : b, "Cannot mix BigInt and Number");
        if (!ta_push(state, ta_unpack_scalar(a)) || !ta_push(state, ta_unpack_scalar(b)) ||
            !ta_bigint_instruction(state, TA_INTRINSIC_BIGINT_ADD)) return false;
        kind = TA_BIGINT;
    } else {
        /* Only the Number, Boolean, null and undefined primitives reach here. */
        if ((left != TA_NUMBER && left != TA_BOOLEAN && left != TA_NULL && left != TA_VOID) ||
            (right != TA_NUMBER && right != TA_BOOLEAN && right != TA_NULL && right != TA_VOID))
            return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double x = left == TA_VOID ? ta_binary64_nan() : ta_unpack_scalar(a);
        double y = right == TA_VOID ? ta_binary64_nan() : ta_unpack_scalar(b);
        return ta_push_slot(state, ta_pack_value(TA_NUMBER, x + y));
    }
    ta_binary64 *top = &state->values[state->value_count - 1];
    *top = ta_pack_value(kind, top->number);
    return true;
}

static bool ta_managed_log(ta_tinyscript_invocation *invocation, ta_wire_request *request, ta_buffer *bytes)
{
    const ta_bigint *value = ta_bigint_at(invocation, ta_pop(invocation));
    if (value == NULL) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    ta_bigint_encoding encoding = value->negative ? TA_BIGINT_CBOR_NEGATIVE : TA_BIGINT_MAGNITUDE;
    if (!ta_bigint_encode(value, bytes, encoding)) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
    request->argument_count = 1;
    request->argument = (ta_wire_value){
        .kind = value->negative ? TA_WIRE_BIGINT_NEGATIVE : TA_WIRE_BIGINT_POSITIVE,
        .bytes = {bytes->data, bytes->length},
    };
    return true;
}

static bool ta_generator_complete(ta_tinyscript_invocation *invocation)
{
    double kind = ta_pop(invocation);
    double value = ta_pop(invocation);
    if (kind != (double)TA_TINYSCRIPT_RETURN && kind != (double)TA_TINYSCRIPT_THROW && kind != (double)TA_RETURN_EMPTY)
        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    invocation->frame_count = 0;
    invocation->value_count = 0;
    invocation->effect = (ta_tinyscript_outcome){.has_result = kind != (double)TA_RETURN_EMPTY, .number = value};
    if (kind == (double)TA_TINYSCRIPT_THROW) invocation->result_type = TA_NUMBER;
    invocation->status = kind == (double)TA_TINYSCRIPT_THROW ? TA_TINYSCRIPT_THROWN : TA_TINYSCRIPT_DONE;
    return false;
}

static bool ta_host_request(ta_tinyscript_invocation *state)
{
    ta_binary64 args = state->values[--state->value_count];
    ta_binary64 method = state->values[--state->value_count];
    ta_string_view name;
    if (ta_tag_kind(method.bits) != TA_STRING || !ta_string_view_at(state, ta_unpack_scalar(method), &name) ||
        !name.units.length || ta_tag_kind(args.bits) != TA_ARRAY)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request requires a method name and an argument array");
    if (state->next_request == UINT64_MAX || !state->host_packet.data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_buffer packet = state->host_packet;
    packet.length = 0;
    ta_writer writer = {&packet, false};
    ta_wire_prefix(&writer, 4, state->next_request);
    ta_tinyscript_status status = ta_cbor_write_text(&writer, name.units);
    if (status == TA_TINYSCRIPT_OK) status = ta_export_cbor(state, args, &packet, state->host_scratch);
    if (status == TA_TINYSCRIPT_UNSUPPORTED)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Host request contains a value outside the CBOR data model");
    if (status != TA_TINYSCRIPT_OK) return ta_runtime_error(state, status);
    state->pending_intrinsic = TA_INTRINSIC_HOST_REQUEST;
    state->effect = (ta_tinyscript_outcome){.request = state->next_request++, .message = {packet.data, packet.length}};
    return ta_runtime_error(state, TA_TINYSCRIPT_EFFECT);
}

static bool ta_effect(ta_tinyscript_invocation *invocation, uint32_t intrinsic)
{
    if (intrinsic == TA_INTRINSIC_LOG_VALUE) {
        ta_binary64 value = invocation->values[--invocation->value_count];
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_NUMBER || kind == TA_BIGINT) {
            intrinsic = kind == TA_NUMBER ? TA_INTRINSIC_LOG_NUMBER : TA_INTRINSIC_BIGINT_LOG;
            if (!ta_push(invocation, ta_unpack_scalar(value))) return false;
        } else {
            if (!ta_value_string(invocation, value)) return false;
            intrinsic = TA_INTRINSIC_STRING_LOG;
        }
    }
    if (invocation->next_request == UINT64_MAX) {
        invocation->status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    uint64_t request_id = invocation->next_request++;
    bool tagged_yield = intrinsic == TA_INTRINSIC_YIELD_VALUE || intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE;
    if (tagged_yield || intrinsic == TA_INTRINSIC_YIELD_NUMBER || intrinsic == TA_INTRINSIC_YIELD_GUARDED) {
        invocation->pending_intrinsic = intrinsic;
        ta_binary64 value = invocation->values[--invocation->value_count];
        invocation->result_bits = value.bits;
        invocation->effect = (ta_tinyscript_outcome){
            .number = tagged_yield && ta_tag_kind(value.bits) != TA_NUMBER ? 0 : value.number, .has_result = 1, .request = request_id,
        };
        invocation->status = TA_TINYSCRIPT_SUSPENDED;
        return false;
    }
    ta_wire_request request = {.id = request_id, .method = ta_text(ta_intrinsics[intrinsic].method)};
    const ta_wire_join *join = NULL;
    ta_buffer message = {invocation->managed.data + invocation->managed.used,
                         invocation->managed.capacity - invocation->managed.used, 0};
    uint8_t magnitude[TA_BIGINT_BYTES];
    if (intrinsic == TA_INTRINSIC_STRING_LOG) {
        ta_string_view view;
        if (!ta_string_view_at(invocation, ta_pop(invocation), &view)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        if (!ta_string_utf8(view.units, &message)) return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        request.argument_count = 1;
        request.argument = (ta_wire_value){.kind = TA_WIRE_BYTES, .bytes = {message.data, message.length}};
        message.data += message.length;
        message.capacity -= message.length;
        message.length = 0;
    } else if (intrinsic == TA_INTRINSIC_BIGINT_LOG) {
        ta_buffer bytes = {magnitude, sizeof magnitude, 0};
        if (!ta_managed_log(invocation, &request, &bytes)) return false;
    } else if (intrinsic == TA_INTRINSIC_LOG_NUMBER) {
        request.argument_count = 1;
        request.argument = (ta_wire_value){.kind = TA_WIRE_NUMBER, .number = ta_pop(invocation)};
    } else if (ta_intrinsics[intrinsic].type == TA_INTRINSIC_BYTES_TO_VOID) {
        double count = ta_pop(invocation);
        double offset = ta_pop(invocation);
        ta_bytes data = invocation->module->data;
        if (offset < 0 || count < 0 || offset > (double)data.length || count > (double)data.length - offset) {
            invocation->status = TA_TINYSCRIPT_TRAP;
            return false;
        }
        request.argument_count = 1;
        request.argument = (ta_wire_value){
            .kind = TA_WIRE_BYTES,
            .bytes = {offset == 0 ? data.data : data.data + (size_t)offset, (size_t)count},
        };
        if (intrinsic == TA_INTRINSIC_LOG_ARGUMENTS) join = &invocation->cli_arguments;
    }
    if (!ta_wire_write_request(&message, &request, join)) {
        invocation->status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    invocation->pending_intrinsic = intrinsic;
    invocation->effect = (ta_tinyscript_outcome){
        .message = {message.data, message.length},
    };
    invocation->status = TA_TINYSCRIPT_EFFECT;
    return false;
}

static bool ta_leave_frame(ta_tinyscript_invocation *invocation)
{
    const ta_frame *frame = &invocation->frames[--invocation->frame_count];
    bool has_result = frame->function->type->result != TA_VOID;
    ta_binary64 value = has_result ? invocation->values[--invocation->value_count] : (ta_binary64){0};
    invocation->value_count = frame->value_base;
    if (frame->return_saved) value = invocation->values[--invocation->value_count];
    if (invocation->frame_count + 1 == invocation->initializing) invocation->initializing = 0;
    if (invocation->frame_count == 0) {
        invocation->result_bits = value.bits;
        if (has_result && invocation->result_type == TA_DYNAMIC && ta_tag_kind(value.bits) == TA_NUMBER)
            invocation->result_type = TA_NUMBER;
        invocation->effect = (ta_tinyscript_outcome){.has_result = has_result,
            .number = invocation->result_type == TA_F32 ? ta_promote_f32((uint32_t)value.bits) :
                (invocation->result_type == TA_I64 || invocation->result_type == TA_DYNAMIC) ? 0 : value.number};
        invocation->status = TA_TINYSCRIPT_DONE;
        return false;
    }
    if (!has_result || !frame->truth_result) return !has_result || ta_push_slot(invocation, value);
    return ta_push_slot(invocation, value) && ta_boolean_result(invocation);
}

static double ta_extremum(uint8_t opcode, double left, double right)
{
    if (left != left || right != right) return ta_binary64_nan();
    if (left == right) {
        ta_binary64 a = {.number = left}, b = {.number = right};
        a.bits = opcode == TA_OP_F64_MIN ? a.bits | b.bits : a.bits & b.bits;
        return a.number;
    }
    return (opcode == TA_OP_F64_MIN ? left < right : left > right) ? left : right;
}

static double ta_arithmetic(uint8_t opcode, double left, double right)
{
    switch (opcode) {
        case TA_OP_I32_EQ: return left == right;
        case TA_OP_F64_ADD: return left + right;
        case TA_OP_F64_SUB: return left - right;
        case TA_OP_F64_MUL: return left * right;
        case TA_OP_F64_DIV: return left / right;
        case TA_OP_F64_EQ: return left == right;
        case TA_OP_F64_NE: return left != right;
        case TA_OP_F64_LT: return left < right;
        case TA_OP_F64_LE: return left <= right;
        case TA_OP_F64_GT: return left > right;
        default: return left >= right;
    }
}


static double ta_integer_value(uint32_t bits)
{
    int32_t number;
    ta_copy(&number, &bits, sizeof bits);
    return (double)number;
}

static bool ta_truncate_integer(ta_tinyscript_invocation *state, uint8_t opcode)
{
    ta_binary64 *top = &state->values[state->value_count - 1];
    double value = ta_round_integral(TA_OP_F64_TRUNC, top->number);
    bool wide = opcode == TA_OP_I64_TRUNC_F64_S || opcode == TA_OP_I64_TRUNC_F64_U;
    bool signed_lane = opcode == TA_OP_I32_TRUNC_F64_S || opcode == TA_OP_I64_TRUNC_F64_S;
    double upper = wide ? 0x1p64 : 0x1p32;
    if (signed_lane) upper *= 0.5;
    if (!(value >= (signed_lane ? -upper : 0) && value < upper)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint64_t bits = value < 0 ? UINT64_C(0) - (uint64_t)(-value) : (uint64_t)value;
    if (wide) top->bits = bits;
    else top->number = ta_integer_value((uint32_t)bits);
    return true;
}

static uint8_t ta_image_byte(const ta_tinyscript_invocation *state, uint64_t address)
{
    const ta_tinyscript_module *module = state->module;
    if (address < module->data.length) return module->data.data[address];
    if (module->input_memory && address >= TA_INPUT_ADDRESS &&
        address < TA_INPUT_ADDRESS + 4 + state->input.length) {
        address -= TA_INPUT_ADDRESS;
        if (address < 4) return (uint8_t)((uint32_t)state->input.length >> (unsigned)(8 * address));
        return state->input.data[address - 4];
    }
    for (uint32_t i = module->data.length ? 0 : module->segment_count; i; --i) {
        const ta_data_segment *segment = &module->segments[i - 1];
        if (address >= segment->offset && address - segment->offset < segment->bytes.length)
            return segment->bytes.data[address - segment->offset];
    }
    return 0;
}

static uint64_t ta_extend_sign(uint64_t value, unsigned width);

static bool ta_access_memory(ta_tinyscript_invocation *state, const ta_instruction *operation)
{
    unsigned index = operation->opcode - TA_OP_I32_LOAD;
    unsigned width = 1u << ta_memory_ops[index].align;
    bool store = operation->opcode >= TA_OP_I32_STORE;
    ta_binary64 value = {0};
    if (store) value = state->values[--state->value_count];
    uint64_t address = (uint64_t)ta_integer_bits(ta_pop(state)) + operation->argument;
    if (address + width > (uint64_t)state->pages * TA_PAGE_BYTES)
        return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool word = ta_memory_ops[index].lane == TA_BOOLEAN;
    if (store) {
        uint64_t bits = word ? ta_integer_bits(value.number) : value.bits;
        for (unsigned i = 0; i < width; ++i)
            *ta_linear_address(state, address + i) = (uint8_t)(bits >> (8 * i));
        return true;
    }
    for (unsigned i = 0; i < width; ++i) {
        uint8_t byte = state->module->memory_writable ? *ta_linear_address(state, address + i) :
            ta_image_byte(state, address + i);
        value.bits |= (uint64_t)byte << (8 * i);
    }
    if (ta_memory_ops[index].sign_extend) value.bits = ta_extend_sign(value.bits, width * 8);
    if (word) value.number = ta_integer_value((uint32_t)value.bits);
    return ta_push_slot(state, value);
}

static bool ta_integer_comparison(uint8_t opcode, int32_t left, int32_t right)
{
    switch (opcode) {
        case TA_OP_I32_EQ: return left == right;
        case TA_OP_I32_NE: return left != right;
        case TA_OP_I32_LT_S: return left < right;
        case TA_OP_I32_GT_S: return left > right;
        case TA_OP_I32_LE_S: return left <= right;
        default: return left >= right;
    }
}

static bool ta_integer_division(ta_tinyscript_invocation *invocation, uint8_t opcode)
{
    double right_value = ta_pop(invocation);
    double *slot = &invocation->values[invocation->value_count - 1].number;
    if (right_value == 0) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
    if (opcode == TA_OP_I32_DIV_U || opcode == TA_OP_I32_REM_U) {
        uint32_t right = ta_integer_bits(right_value);
        uint32_t left = ta_integer_bits(*slot);
        *slot = ta_integer_value(opcode == TA_OP_I32_DIV_U ? left / right : left % right);
        return true;
    }
    int32_t left = (int32_t)*slot;
    int32_t right = (int32_t)right_value;
    if (left == INT32_MIN && right == -1) {
        if (opcode == TA_OP_I32_DIV_S) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
        *slot = 0;
    } else {
        *slot = opcode == TA_OP_I32_DIV_S ? left / right : left % right;
    }
    return true;
}

static uint32_t ta_integer_binary(uint8_t opcode, uint32_t left, uint32_t right)
{
    uint32_t shift = right & 31u;
    switch (opcode) {
        case TA_OP_I32_ADD: return left + right;
        case TA_OP_I32_SUB: return left - right;
        case TA_OP_I32_MUL: return left * right;
        case TA_OP_I32_LT_U: return left < right;
        case TA_OP_I32_GT_U: return left > right;
        case TA_OP_I32_LE_U: return left <= right;
        case TA_OP_I32_GE_U: return left >= right;
        case TA_OP_I32_AND: return left & right;
        case TA_OP_I32_OR: return left | right;
        case TA_OP_I32_XOR: return left ^ right;
        case TA_OP_I32_SHL: return left << shift;
        case TA_OP_I32_SHR_U: return left >> shift;
        case TA_OP_I32_SHR_S: {
            uint32_t sign = left & UINT32_C(0x80000000);
            uint32_t mask = sign != 0 && shift != 0 ? UINT32_MAX << (32u - shift) : 0;
            return (left >> shift) | mask;
        }
        case TA_OP_I32_ROTL: return (left << shift) | (left >> ((32u - shift) & 31u));
        default: return (left >> shift) | (left << ((32u - shift) & 31u));
    }
}

static uint32_t ta_integer_count(uint8_t opcode, uint32_t bits)
{
    uint32_t count = 0;
    if (opcode == TA_OP_I32_POPCNT) {
        while (bits != 0) {
            bits &= bits - 1;
            ++count;
        }
        return count;
    }
    if (bits == 0) return 32;
    if (opcode == TA_OP_I32_CTZ) {
        while ((bits & 1u) == 0) {
            bits >>= 1;
            ++count;
        }
    } else {
        while ((bits & UINT32_C(0x80000000)) == 0) {
            bits <<= 1;
            ++count;
        }
    }
    return count;
}

static bool ta_invoke_math_opcode(ta_tinyscript_invocation *state, uint8_t opcode, ta_native_arguments args)
{
    double result;
    if (opcode == TA_OP_F64_MIN || opcode == TA_OP_F64_MAX) {
        result = opcode == TA_OP_F64_MIN ? ta_binary64_infinity() : -ta_binary64_infinity();
        for (uint32_t i = 0; i < args.count; ++i) {
            double next;
            if (!ta_require_number(state, args.values[i], &next)) return false;
            result = ta_extremum(opcode, result, next);
        }
    } else {
        ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
        if (!ta_require_number(state, first, &result)) return false;
        switch (opcode) {
            case TA_OP_F32_DEMOTE_F64: result = ta_promote_f32(ta_demote_f64(result)); break;
            case TA_OP_F64_SQRT: result = ta_square_root(result); break;
            case TA_OP_F64_ABS: {
                ta_binary64 value = {.number = result};
                value.bits &= UINT64_MAX >> 1;
                result = value.number;
                break;
            }
            default: result = ta_round_integral(opcode, result); break;
        }
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, result));
}

static bool ta_invoke_math_exact(ta_tinyscript_invocation *state, uint32_t method, ta_binary64 first, ta_binary64 second)
{
    double x;
    if (!ta_require_number(state, first, &x)) return false;
    switch (method) {
        case TA_NATIVE_STATIC_MATH_POW: case TA_NATIVE_STATIC_MATH_IMUL: {
            double y;
            if (!ta_require_number(state, second, &y)) return false;
            x = method == TA_NATIVE_STATIC_MATH_POW ? ta_number_power(x, y) : ta_integer_value(ta_number_word(x) * ta_number_word(y));
            break;
        }
        case TA_NATIVE_STATIC_MATH_CLZ32: x = ta_integer_count(TA_OP_I32_CLZ, ta_number_word(x)); break;
        case TA_NATIVE_STATIC_MATH_SIGN: x = x > 0 ? 1 : x < 0 ? -1 : x; break;
        case TA_NATIVE_STATIC_MATH_F16ROUND: x = ta_round_f16(x); break;
        case TA_NATIVE_STATIC_MATH_ROUND: {
            double integral = ta_round_integral(TA_OP_F64_TRUNC, x);
            double fraction = x - integral;
            x = fraction >= 0.5 ? integral + 1 : fraction < -0.5 ? integral - 1 : integral;
            break;
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, x));
}

static uint64_t ta_extend_sign(uint64_t value, unsigned width)
{
    uint64_t sign = UINT64_C(1) << (width - 1);
    return ((value & (sign + sign - 1)) ^ sign) - sign;
}

static bool ta_wide_compare(uint8_t opcode, uint64_t left, uint64_t right)
{
    /* Flipping the sign bit maps signed order to unsigned order. */
    const uint64_t sign = UINT64_C(1) << 63;
    switch (opcode) {
        case TA_OP_I64_EQ: return left == right;
        case TA_OP_I64_NE: return left != right;
        case TA_OP_I64_LT_S: return (left ^ sign) < (right ^ sign);
        case TA_OP_I64_GT_S: return (left ^ sign) > (right ^ sign);
        case TA_OP_I64_LE_S: return (left ^ sign) <= (right ^ sign);
        case TA_OP_I64_GE_S: return (left ^ sign) >= (right ^ sign);
        case TA_OP_I64_LT_U: return left < right;
        case TA_OP_I64_GT_U: return left > right;
        case TA_OP_I64_LE_U: return left <= right;
        default: return left >= right;
    }
}

static uint64_t ta_wide_count(uint8_t opcode, uint64_t value)
{
    uint32_t low = (uint32_t)value;
    uint32_t high = (uint32_t)(value >> 32);
    if (opcode == TA_OP_I64_POPCNT)
        return ta_integer_count(TA_OP_I32_POPCNT, low) + ta_integer_count(TA_OP_I32_POPCNT, high);
    if (opcode == TA_OP_I64_CTZ)
        return low ? ta_integer_count(TA_OP_I32_CTZ, low) : 32 + ta_integer_count(TA_OP_I32_CTZ, high);
    return high ? ta_integer_count(TA_OP_I32_CLZ, high) : 32 + ta_integer_count(TA_OP_I32_CLZ, low);
}

static bool ta_wide_binary(ta_tinyscript_invocation *state, uint8_t opcode)
{
    uint64_t right = state->values[--state->value_count].bits;
    ta_binary64 *slot = &state->values[state->value_count - 1];
    uint64_t left = slot->bits;
    unsigned shift = (unsigned)(right & 63);
    switch (opcode) {
        case TA_OP_I64_ADD: slot->bits = left + right; break;
        case TA_OP_I64_SUB: slot->bits = left - right; break;
        case TA_OP_I64_MUL: slot->bits = left * right; break;
        case TA_OP_I64_DIV_S: case TA_OP_I64_REM_S: {
            uint64_t sign = UINT64_C(1) << 63;
            if (right == 0 || (opcode == TA_OP_I64_DIV_S && left == sign && right == UINT64_MAX))
                return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            uint64_t a = (left & sign) ? 0 - left : left;
            uint64_t b = (right & sign) ? 0 - right : right;
            uint64_t magnitude = opcode == TA_OP_I64_DIV_S ? a / b : a % b;
            uint64_t polarity = opcode == TA_OP_I64_DIV_S ? left ^ right : left;
            slot->bits = (polarity & sign) ? 0 - magnitude : magnitude;
            break;
        }
        case TA_OP_I64_DIV_U: case TA_OP_I64_REM_U:
            if (right == 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            slot->bits = opcode == TA_OP_I64_DIV_U ? left / right : left % right;
            break;
        case TA_OP_I64_AND: slot->bits = left & right; break;
        case TA_OP_I64_OR: slot->bits = left | right; break;
        case TA_OP_I64_XOR: slot->bits = left ^ right; break;
        case TA_OP_I64_SHL: slot->bits = left << shift; break;
        case TA_OP_I64_SHR_S: slot->bits = (left >> 63) ? ~(~left >> shift) : left >> shift; break;
        case TA_OP_I64_SHR_U: slot->bits = left >> shift; break;
        case TA_OP_I64_ROTL: slot->bits = (left << shift) | (left >> ((0u - shift) & 63)); break;
        default: slot->bits = (left >> shift) | (left << ((0u - shift) & 63)); break;
    }
    return true;
}

static void ta_branch(ta_tinyscript_invocation *invocation, ta_frame *frame,
                      const ta_instruction *operation)
{
    if (operation->trims_stack) {
        uint32_t base = frame->value_base + operation->block_end;
        if (operation->carries_value) invocation->values[base++] = invocation->values[--invocation->value_count];
        invocation->value_count = base;
    }
    frame->position = operation->target;
}

static bool ta_collect_paused(ta_tinyscript_invocation *state, ta_buffer scratch, ta_tinyscript_collection *result);

/* At this boundary all guest operands still live in the frame and value
 * stack. The free gap between payloads and handles provides planner space.
 * A large live set can exhaust this scratch. Defer the next attempt so a
 * nearly full heap can continue executing allocation-free guest code. */
static void ta_collect_under_pressure(ta_tinyscript_invocation *state)
{
    size_t gap = state->managed.capacity - state->managed.used;
    ta_buffer scratch = {state->managed.data + state->managed.used, gap, 0};
    ta_tinyscript_collection result;
    ta_collect_paused(state, scratch, &result);
    gap = state->managed.capacity - state->managed.used;
    state->collect_below = gap / 2;
}

/* Slower-path binary32 operations use raw lanes. Handle whole instruction
 * families here so the JS binary64 register executor stays independent. */
static bool ta_step_f32(ta_tinyscript_invocation *state, const ta_instruction *op)
{
    uint8_t code = op->opcode;
    if (code == TA_OP_F32_CONST) return ta_push_slot(state, (ta_binary64){.bits = op->bits});
    if (code >= TA_OP_F32_EQ && code <= TA_OP_F32_GE) {
        double right = ta_promote_f32((uint32_t)state->values[--state->value_count].bits);
        ta_binary64 *left = &state->values[state->value_count - 1];
        left->number = ta_arithmetic((uint8_t)(TA_OP_F64_EQ + code - TA_OP_F32_EQ), ta_promote_f32((uint32_t)left->bits), right);
        return true;
    }
    if (code >= TA_OP_F32_ADD && code <= TA_OP_F32_COPYSIGN) {
        uint32_t right = (uint32_t)state->values[--state->value_count].bits;
        ta_binary64 *left = &state->values[state->value_count - 1];
        left->bits = ta_f32_binary(code, (uint32_t)left->bits, right);
        return true;
    }
    if (!state->value_count) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 *top = &state->values[state->value_count - 1];
    if (code >= TA_OP_F32_ABS && code <= TA_OP_F32_SQRT) {
        top->bits = ta_f32_unary(code, (uint32_t)top->bits);
        return true;
    }
    switch (code) {
        case TA_OP_F32_DEMOTE_F64: top->bits = ta_demote_f64(top->number); break;
        case TA_OP_F64_PROMOTE_F32: top->number = ta_promote_f32((uint32_t)top->bits); break;
        case TA_OP_F32_REINTERPRET_I32: top->bits = ta_integer_bits(top->number); break;
        case TA_OP_I32_REINTERPRET_F32: top->number = ta_integer_value((uint32_t)top->bits); break;
        case TA_OP_F32_CONVERT_I32_U: top->bits = ta_integer_f32(ta_integer_bits(top->number), false); break;
        case TA_OP_F32_CONVERT_I32_S: top->bits = ta_demote_f64(top->number); break;
        case TA_OP_F32_CONVERT_I64_S: case TA_OP_F32_CONVERT_I64_U: {
            bool negative = code == TA_OP_F32_CONVERT_I64_S && top->bits >> 63;
            top->bits = ta_integer_f32(negative ? UINT64_C(0) - top->bits : top->bits, negative);
            break;
        }
        case TA_OP_I32_TRUNC_F32_S: case TA_OP_I32_TRUNC_F32_U:
        case TA_OP_I64_TRUNC_F32_S: case TA_OP_I64_TRUNC_F32_U:
            top->number = ta_promote_f32((uint32_t)top->bits);
            return ta_truncate_integer(state, (uint8_t)(code + 2));
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    return true;
}

static bool ta_unwind(ta_tinyscript_invocation *state, uint32_t tag, uint8_t lane, bool carries, ta_binary64 payload)
{
    for (uint32_t depth = state->frame_count; depth; --depth) {
        ta_frame *frame = &state->frames[depth - 1];
        const ta_prepared_function *fn = frame->function;
        uint32_t site = frame->position - 1;
        const ta_handler *best = NULL;
        for (uint32_t i = 0; i < fn->handler_count; ++i) {
            const ta_handler *entry = &fn->handlers[i];
            if ((entry->tag == tag || entry->tag == TA_NO_TARGET) && entry->opening < site &&
                site < fn->instructions[entry->opening].block_end - 1 &&
                (!best || entry->opening > best->opening)) best = entry;
        }
        if (!best) continue;
        state->frame_count = depth;
        state->value_count = frame->value_base + best->base;
        frame->position = best->target;
        if (best->tag != TA_NO_TARGET && carries) return ta_push_slot(state, payload);
        return true;
    }
    state->frame_count = 0;
    state->value_count = 0;
    state->result_type = lane;
    state->result_bits = payload.bits;
    state->effect = (ta_tinyscript_outcome){.has_result = carries,
        .number = state->result_type == TA_F32 ? ta_promote_f32((uint32_t)payload.bits) :
            state->result_type == TA_NUMBER || state->result_type == TA_BOOLEAN ? payload.number : 0};
    return ta_runtime_error(state, TA_TINYSCRIPT_THROWN);
}

static bool ta_throw_tag(ta_tinyscript_invocation *state, uint32_t tag)
{
    const ta_type *type = state->module->tags[tag];
    bool carries = type->count == 1;
    ta_binary64 value = carries ? state->values[state->value_count - 1] : (ta_binary64){0};
    uint8_t lane = state->module->exception_tag == tag + 1 ? TA_DYNAMIC : carries ? type->arguments[0] : TA_VOID;
    return ta_unwind(state, tag, lane, carries, value);
}

static bool ta_dispatch_error(ta_tinyscript_invocation *state)
{
    unsigned kind = state->pending_error;
    state->pending_error = 0;
    if (!ta_ascii_value(state, ta_text(state->error_message))) return false;
    ta_binary64 message = state->values[--state->value_count];
    if (!ta_push(state, kind) || !ta_push_slot(state, message) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    ta_binary64 value = ta_pack_value(TA_RECORD, ta_pop(state));
    state->status = TA_TINYSCRIPT_YIELD;
    /* With no declared JS tag a native WASM catch_all may still receive it. */
    return ta_unwind(state, state->module->exception_tag - 1, TA_DYNAMIC, true, value);
}

/* Operators enter a guest frame only when an ordinary object needs
 * conversion. Primitive operations keep their original native kernel. */
static bool ta_coercion_required(const ta_tinyscript_invocation *state, const ta_prepared_function *import, unsigned intrinsic)
{
    const ta_binary64 *args = state->values + state->value_count - import->type->count;
    unsigned mask = ta_intrinsics[intrinsic].coerce_mask;
    if (intrinsic == TA_INTRINSIC_PROPERTY_READ || intrinsic == TA_INTRINSIC_PROPERTY_WRITE ||
        intrinsic == TA_INTRINSIC_PROPERTY_DELETE) {
        uint8_t receiver = ta_tag_kind(args[0].bits);
        if (receiver == TA_NULL || receiver == TA_VOID) return false;
    }
    if (intrinsic == TA_INTRINSIC_VALUE_LOOSE_EQUAL) {
        uint8_t a = ta_tag_kind(args[0].bits), b = ta_tag_kind(args[1].bits);
        if (a == TA_NULL || a == TA_VOID || b == TA_NULL || b == TA_VOID || (ta_object_type(a) && ta_object_type(b)))
            return false;
    }
    return ((mask & 1u) && ta_tag_kind(args[0].bits) == TA_RECORD) ||
           ((mask & 2u) && ta_tag_kind(args[1].bits) == TA_RECORD);
}

static bool ta_step(ta_tinyscript_invocation *invocation, ta_frame *frame, const ta_instruction *operation)
{
    switch (operation->opcode) {
        case TA_OP_I64_CONST: return ta_push_slot(invocation, (ta_binary64){.bits = operation->bits});
        case TA_OP_I64_REINTERPRET_F64: case TA_OP_F64_REINTERPRET_I64: break;
        case TA_OP_I64_EQZ: case TA_OP_I32_WRAP_I64:
        case TA_OP_I64_EXTEND_I32_S: case TA_OP_I64_EXTEND_I32_U:
        case TA_OP_I64_EXTEND8_S: case TA_OP_I64_EXTEND16_S: case TA_OP_I64_EXTEND32_S:
        case TA_OP_I64_CLZ: case TA_OP_I64_CTZ: case TA_OP_I64_POPCNT: {
            ta_binary64 *top = &invocation->values[invocation->value_count - 1];
            switch (operation->opcode) {
                case TA_OP_I64_EQZ: top->number = top->bits == 0; break;
                case TA_OP_I32_WRAP_I64: top->number = ta_integer_value((uint32_t)top->bits); break;
                case TA_OP_I64_EXTEND_I32_S: top->bits = ta_extend_sign(ta_integer_bits(top->number), 32); break;
                case TA_OP_I64_EXTEND_I32_U: top->bits = ta_integer_bits(top->number); break;
                case TA_OP_I64_EXTEND8_S: top->bits = ta_extend_sign(top->bits, 8); break;
                case TA_OP_I64_EXTEND16_S: top->bits = ta_extend_sign(top->bits, 16); break;
                case TA_OP_I64_EXTEND32_S: top->bits = ta_extend_sign(top->bits, 32); break;
                default: top->bits = ta_wide_count(operation->opcode, top->bits); break;
            }
            break;
        }
        case TA_OP_I64_EQ: case TA_OP_I64_NE: case TA_OP_I64_LT_S: case TA_OP_I64_LT_U:
        case TA_OP_I64_GT_S: case TA_OP_I64_GT_U: case TA_OP_I64_LE_S: case TA_OP_I64_LE_U:
        case TA_OP_I64_GE_S: case TA_OP_I64_GE_U: {
            uint64_t right = invocation->values[--invocation->value_count].bits;
            ta_binary64 *left = &invocation->values[invocation->value_count - 1];
            left->number = ta_wide_compare(operation->opcode, left->bits, right);
            break;
        }
        case TA_OP_I64_ADD: case TA_OP_I64_SUB: case TA_OP_I64_MUL: case TA_OP_I64_DIV_S:
        case TA_OP_I64_DIV_U: case TA_OP_I64_REM_S: case TA_OP_I64_REM_U: case TA_OP_I64_AND:
        case TA_OP_I64_OR: case TA_OP_I64_XOR: case TA_OP_I64_SHL: case TA_OP_I64_SHR_S:
        case TA_OP_I64_SHR_U: case TA_OP_I64_ROTL: case TA_OP_I64_ROTR:
            return ta_wide_binary(invocation, operation->opcode);
        case TA_OP_GLOBAL_GET:
            return ta_push_slot(invocation, operation->global_slot ? invocation->globals[operation->global_slot - 1] :
                (ta_binary64){.bits = operation->bits});
        case TA_OP_GLOBAL_SET:
            invocation->globals[operation->global_slot - 1] = invocation->values[--invocation->value_count]; break;
        case TA_OP_LOCAL_GET: return ta_push_slot(invocation, frame->locals[operation->argument]);
        case TA_OP_LOCAL_TEE: frame->locals[operation->argument] = invocation->values[invocation->value_count - 1]; break;
        case TA_OP_LOCAL_SET: frame->locals[operation->argument] = invocation->values[--invocation->value_count]; break;
        case TA_OP_I32_CONST: case TA_OP_F64_CONST: return ta_push(invocation, operation->number);
        case TA_OP_DROP: --invocation->value_count; break;
        case TA_OP_I32_LOAD: case TA_OP_I64_LOAD: case TA_OP_F32_LOAD: case TA_OP_F64_LOAD:
        case TA_OP_I32_LOAD8_S: case TA_OP_I32_LOAD8_U: case TA_OP_I32_LOAD16_S: case TA_OP_I32_LOAD16_U:
        case TA_OP_I64_LOAD8_S: case TA_OP_I64_LOAD8_U: case TA_OP_I64_LOAD16_S: case TA_OP_I64_LOAD16_U:
        case TA_OP_I64_LOAD32_S: case TA_OP_I64_LOAD32_U:
        case TA_OP_I32_STORE: case TA_OP_I64_STORE: case TA_OP_F32_STORE: case TA_OP_F64_STORE:
        case TA_OP_I32_STORE8: case TA_OP_I32_STORE16:
        case TA_OP_I64_STORE8: case TA_OP_I64_STORE16: case TA_OP_I64_STORE32:
            return ta_access_memory(invocation, operation);
        case TA_OP_MEMORY_SIZE: return ta_push(invocation, invocation->pages);
        case TA_OP_MEMORY_GROW: {
            uint32_t delta = ta_integer_bits(ta_pop(invocation)), previous = invocation->pages;
            return ta_push(invocation, ta_grow_memory(invocation, delta) ? (double)previous : -1);
        }
        case TA_OP_I32_EQ: case TA_OP_I32_NE: case TA_OP_I32_LT_S: case TA_OP_I32_GT_S:
        case TA_OP_I32_LE_S: case TA_OP_I32_GE_S: {
            int32_t right = (int32_t)ta_pop(invocation);
            double *left = &invocation->values[invocation->value_count - 1].number;
            *left = ta_integer_comparison(operation->opcode, (int32_t)*left, right);
            break;
        }
        case TA_OP_I32_DIV_S: case TA_OP_I32_DIV_U: case TA_OP_I32_REM_S: case TA_OP_I32_REM_U:
            return ta_integer_division(invocation, operation->opcode);
        case TA_OP_I32_ADD: case TA_OP_I32_SUB: case TA_OP_I32_MUL:
        case TA_OP_I32_LT_U: case TA_OP_I32_GT_U: case TA_OP_I32_LE_U: case TA_OP_I32_GE_U:
        case TA_OP_I32_AND: case TA_OP_I32_OR: case TA_OP_I32_XOR: case TA_OP_I32_SHL:
        case TA_OP_I32_SHR_S: case TA_OP_I32_SHR_U: case TA_OP_I32_ROTL: case TA_OP_I32_ROTR: {
            uint32_t right = ta_integer_bits(ta_pop(invocation));
            double *slot = &invocation->values[invocation->value_count - 1].number;
            *slot = ta_integer_value(ta_integer_binary(operation->opcode, ta_integer_bits(*slot), right));
            break;
        }
        case TA_OP_I32_CLZ: case TA_OP_I32_CTZ: case TA_OP_I32_POPCNT: {
            double *slot = &invocation->values[invocation->value_count - 1].number;
            *slot = ta_integer_count(operation->opcode, ta_integer_bits(*slot));
            break;
        }
        case TA_OP_I32_EQZ: invocation->values[invocation->value_count - 1].number = invocation->values[invocation->value_count - 1].number == 0; break;
        case TA_OP_I32_TRUNC_F64_S: case TA_OP_I32_TRUNC_F64_U:
        case TA_OP_I64_TRUNC_F64_S: case TA_OP_I64_TRUNC_F64_U: return ta_truncate_integer(invocation, operation->opcode);
        case TA_OP_I32_EXTEND8_S: case TA_OP_I32_EXTEND16_S: {
            ta_binary64 *top = &invocation->values[invocation->value_count - 1];
            top->number = ta_integer_value((uint32_t)ta_extend_sign(ta_integer_bits(top->number),
                operation->opcode == TA_OP_I32_EXTEND8_S ? 8u : 16u));
            break;
        }
        case TA_OP_F64_CONVERT_I64_S: case TA_OP_F64_CONVERT_I64_U: {
            ta_binary64 *top = &invocation->values[invocation->value_count - 1];
            uint64_t bits = top->bits;
            top->number = operation->opcode == TA_OP_F64_CONVERT_I64_S && bits >> 63
                ? -(double)(UINT64_C(0) - bits) : (double)bits;
            break;
        }
        case TA_OP_F64_CONVERT_I32_U: {
            double *top = &invocation->values[invocation->value_count - 1].number;
            *top = ta_integer_bits(*top);
            break;
        }
        case TA_OP_F64_SQRT: {
            double *top = &invocation->values[invocation->value_count - 1].number;
            *top = ta_square_root(*top);
            break;
        }
        case TA_OP_F64_COPYSIGN: {
            uint64_t sign = invocation->values[--invocation->value_count].bits & (UINT64_C(1) << 63);
            uint64_t *bits = &invocation->values[invocation->value_count - 1].bits;
            *bits = (*bits & (UINT64_MAX >> 1)) | sign;
            break;
        }
        case TA_OP_F64_CONVERT_I32_S: break; /* The scalar stack already stores signed i32 exactly as double. */
        case TA_OP_F64_ABS: {
            double *slot = &invocation->values[invocation->value_count - 1].number;
            ta_binary64 value = {.number = *slot};
            value.bits &= UINT64_MAX >> 1;
            *slot = value.number;
            break;
        }
        case TA_OP_F64_NEAREST: case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: {
            double *slot = &invocation->values[invocation->value_count - 1].number;
            *slot = ta_round_integral(operation->opcode, *slot);
            break;
        }
        case TA_OP_F64_MIN: case TA_OP_F64_MAX: {
            double right = ta_pop(invocation);
            double *left = &invocation->values[invocation->value_count - 1].number;
            *left = ta_extremum(operation->opcode, *left, right);
            break;
        }
        case TA_OP_F64_NEG: invocation->values[invocation->value_count - 1].bits ^= UINT64_C(1) << 63; break;
        case TA_OP_F64_ADD: case TA_OP_F64_SUB: case TA_OP_F64_MUL: case TA_OP_F64_DIV:
        case TA_OP_F64_EQ: case TA_OP_F64_NE: case TA_OP_F64_LT: case TA_OP_F64_LE:
        case TA_OP_F64_GT: case TA_OP_F64_GE: {
            double right = ta_pop(invocation);
            double *left = &invocation->values[invocation->value_count - 1].number;
            *left = ta_arithmetic(operation->opcode, *left, right);
            break;
        }
        case TA_OP_THROW: return ta_throw_tag(invocation, operation->argument);
        case TA_OP_TRY_TABLE: case TA_OP_BLOCK: case TA_OP_LOOP: break;
        case TA_OP_IF: if (ta_pop(invocation) == 0) frame->position = operation->target; break;
        case TA_OP_ELSE: frame->position = operation->target; break;
        case TA_OP_BR_TABLE: {
            uint32_t index = ta_integer_bits(ta_pop(invocation));
            ta_jump dest = operation->jumps[index < operation->argument ? index : operation->argument];
            uint32_t base = frame->value_base + dest.base;
            if (operation->carries_value) invocation->values[base++] = invocation->values[--invocation->value_count];
            invocation->value_count = base;
            frame->position = dest.target;
            break;
        }
        case TA_OP_BR: ta_branch(invocation, frame, operation); break;
        case TA_OP_BR_IF: if (ta_pop(invocation) != 0) ta_branch(invocation, frame, operation); break;
        case TA_OP_END:
            if (frame->position == frame->function->count) return ta_leave_frame(invocation);
            break;
        case TA_OP_RETURN: return ta_leave_frame(invocation);
        case TA_OP_CALL: case TA_OP_CALL_INDIRECT: {
            uint32_t callee = operation->argument;
            if (operation->opcode == TA_OP_CALL_INDIRECT) {
                const ta_funcref_table *table = &invocation->module->tables[operation->table_index];
                uint32_t slot = ta_integer_bits(ta_pop(invocation));
                if (slot >= table->length || table->slots[slot] == 0)
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                callee = table->slots[slot] - 1;
                const ta_type *actual = invocation->module->functions[callee].type;
                const ta_type *expected = &invocation->module->types[operation->argument];
                if (actual != expected && (actual->result != expected->result ||
                    !ta_equal((ta_bytes){actual->arguments, actual->count},
                              (ta_bytes){expected->arguments, expected->count})))
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
            }
            if (callee < invocation->module->import_count) {
                if (invocation->managed.capacity - invocation->managed.used < invocation->collect_below)
                    ta_collect_under_pressure(invocation);
                uint32_t intrinsic = invocation->module->imports[callee];
                if (intrinsic == TA_INTRINSIC_SHAPE_LITERAL)
                    return ta_construct_literal(invocation, invocation->module->functions[callee].type->count - 1);
                const ta_prepared_function *import = &invocation->module->functions[callee];
                if (import->coercion && ta_coercion_required(invocation, import, intrinsic))
                    return ta_start_frame(invocation, &invocation->module->functions[import->coercion - 1]) ||
                        ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
                if ((intrinsic >= TA_INTRINSIC_BIGINT_LITERAL && intrinsic <= TA_INTRINSIC_BIGINT_COMPARE) ||
                    intrinsic == TA_INTRINSIC_BIGINT_NONZERO || intrinsic == TA_INTRINSIC_BIGINT_DIVIDE ||
                    intrinsic == TA_INTRINSIC_BIGINT_REMAINDER || intrinsic == TA_INTRINSIC_BIGINT_POWER)
                    return ta_bigint_instruction(invocation, intrinsic);
                if (intrinsic >= TA_INTRINSIC_VALUE_TO_NUMBER && intrinsic <= TA_INTRINSIC_VALUE_TO_BIGINT)
                    return ta_value_convert(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_VALUE_NUMBER_PREDICATE) return ta_value_predicate(invocation);
                if (intrinsic >= TA_INTRINSIC_SET_ADD_VALUE && intrinsic <= TA_INTRINSIC_SET_DELETE_VALUE)
                    return ta_set_instruction(invocation, intrinsic);
                if (intrinsic >= TA_INTRINSIC_MAP_NEW && intrinsic <= TA_INTRINSIC_MAP_CLEAR)
                    return ta_map_instruction(invocation, intrinsic);
                if (invocation->has_guest_accessors && (intrinsic == TA_INTRINSIC_ARRAY_READ || intrinsic == TA_INTRINSIC_ARRAY_WRITE)) {
                    bool write = intrinsic == TA_INTRINSIC_ARRAY_WRITE;
                    ta_binary64 value = write ? invocation->values[--invocation->value_count] : ta_pack_value(TA_VOID, 0);
                    double index = ta_pop(invocation), array = ta_pop(invocation);
                    if (!ta_push_slot(invocation, ta_pack_value(TA_ARRAY, array)) ||
                        !ta_push_slot(invocation, ta_pack_value(TA_NUMBER, index)) || (write && !ta_push_slot(invocation, value))) return false;
                    return ta_vm_property_on(invocation, write ? TA_INTRINSIC_PROPERTY_WRITE : TA_INTRINSIC_PROPERTY_READ, NULL);
                }
                if ((intrinsic >= TA_INTRINSIC_ARRAY_NEW && intrinsic <= TA_INTRINSIC_ARRAY_UNPACK) ||
                    intrinsic == TA_INTRINSIC_ARRAY_WRITE || intrinsic == TA_INTRINSIC_ARRAY_HAS || intrinsic == TA_INTRINSIC_ARRAY_SET_LENGTH ||
                    (intrinsic >= TA_INTRINSIC_ARRAY_POP && intrinsic <= TA_INTRINSIC_ARRAY_IS_ARRAY))
                    return ta_array_instruction(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_SET_FROM_ARRAY || intrinsic == TA_INTRINSIC_MAP_FROM_ARRAY)
                    return ta_construct_table(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_VALUE_DEFAULT) {
                    ta_binary64 fallback = invocation->values[--invocation->value_count];
                    ta_binary64 *value = &invocation->values[invocation->value_count - 1];
                    if (value->bits == ta_tag_prefix(TA_VOID) || value->bits == ta_tag_prefix(TA_NULL)) *value = fallback;
                    return true;
                }
                if (intrinsic >= TA_INTRINSIC_ITER_MAKE && intrinsic <= TA_INTRINSIC_ITER_RESULT_VALUE)
                    return ta_iter_instruction(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_MAP_CONSUME || intrinsic == TA_INTRINSIC_SET_CONSUME) {
                    ta_binary64 element = invocation->values[--invocation->value_count];
                    ta_ordered_table *table = ta_table_at(invocation, ta_pop(invocation), intrinsic == TA_INTRINSIC_MAP_CONSUME ? TA_MAP : TA_SET);
                    return table ? ta_table_consume(invocation, table, element) : ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                }
                if (intrinsic >= TA_INTRINSIC_SYMBOL_NEW && intrinsic <= TA_INTRINSIC_SYMBOL_DESCRIPTION) return ta_symbol_operation(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_OWN_ENUMERABLE) {
                    ta_binary64 name = invocation->values[--invocation->value_count], source = invocation->values[--invocation->value_count];
                    return ta_own_test(invocation, TA_NATIVE_PROPERTYISENUMERABLE, (ta_property_query){source, name});
                }
                if (intrinsic == TA_INTRINSIC_COLLECT_OWN_VALUE) return ta_collect_own_value(invocation);
                if (intrinsic >= TA_INTRINSIC_OBJECT_KEYS && intrinsic <= TA_INTRINSIC_REFLECT_KEYS) {
                    if ((intrinsic == TA_INTRINSIC_OBJECT_VALUES || intrinsic == TA_INTRINSIC_OBJECT_ENTRIES) &&
                        ta_needs_own_visits(invocation, invocation->values[invocation->value_count - 1])) {
                        ta_binary64 source = invocation->values[--invocation->value_count];
                        return ta_begin_values(invocation, source, intrinsic, false, false);
                    }
                    return ta_enumerate(invocation, intrinsic);
                }
                if (intrinsic >= TA_INTRINSIC_CELL_NEW && intrinsic <= TA_INTRINSIC_CELL_INIT)
                    return ta_closure_operation(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_WEAK_REF_NEW || intrinsic == TA_INTRINSIC_WEAK_REF_DEREF)
                    return ta_weak_ref_instruction(invocation, intrinsic);
                if (intrinsic >= TA_INTRINSIC_WEAK_MAP_NEW && intrinsic <= TA_INTRINSIC_WEAK_SET_CONSUME)
                    return ta_weak_instruction(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_ARGUMENT_LENGTH || intrinsic == TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH)
                    return ta_argument_length(invocation, intrinsic == TA_INTRINSIC_BOUNDED_ARGUMENT_LENGTH);
                if (intrinsic == TA_INTRINSIC_ARRAY_CONCAT_ITEM) return ta_concat_item(invocation);
                if (intrinsic == TA_INTRINSIC_ARRAY_CONCAT_FINISH) {
                    const ta_array *out = ta_array_at(invocation, invocation->values[invocation->value_count - 1].number);
                    if (!out) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                    return !out->concat_high || ta_language_error(invocation, TA_ERROR_RANGEERROR, "Invalid array length");
                }
                if (intrinsic == TA_INTRINSIC_ARRAY_NUMBER_SPAN) return ta_array_number_span(invocation);
                if (intrinsic == TA_INTRINSIC_FUNCTION_SLOT || intrinsic == TA_INTRINSIC_DISPATCH_SLOT) {
                    ta_binary64 value = invocation->values[--invocation->value_count];
                    uint8_t kind = ta_tag_kind(value.bits);
                    uint32_t slot = (uint32_t)value.bits;
                    if (kind == TA_NATIVE && slot > 0 && slot < TA_NATIVE_COUNT) {
                        if (intrinsic == TA_INTRINSIC_DISPATCH_SLOT) return ta_push(invocation, 1);
                        /* Legacy images used one table slot per original native. */
                        if (slot <= TA_NATIVE_ISPROTOTYPEOF) return ta_push(invocation, slot);
                        if (slot == TA_NATIVE_ERROR_TOSTRING) return ta_push(invocation, TA_FIRST_GUEST_SLOT - 1);
                    }
                    if (kind == TA_FUNCTION) {
                        uint32_t target = ta_function_target(invocation, ta_unpack_scalar(value));
                        if (target) return ta_push(invocation, target);
                    }
                    if (kind != TA_NATIVE && kind != TA_FUNCTION)
                        return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Value is not callable");
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                }
                if (intrinsic == TA_INTRINSIC_ARRAY_DEFINE_ELEMENT) return ta_define_array_result(invocation);
                if (intrinsic == TA_INTRINSIC_ARRAY_DEFAULT_SPECIES)
                    return ta_push(invocation, ta_default_array_species(invocation, invocation->values[--invocation->value_count]));
                if (intrinsic == TA_INTRINSIC_EMPTY_REDUCE) return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Reduce of empty array with no initial value");
                if (intrinsic == TA_INTRINSIC_CONSTRUCT_BOUND_FRAME)
                    return ta_call_native(invocation, invocation->module->functions[callee].type->count - 4u, true, true, true);
                if (intrinsic == TA_INTRINSIC_CALL_NATIVE_FRAME || intrinsic == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME)
                    return ta_call_native(invocation, invocation->module->functions[callee].type->count - 3u, true,
                                          intrinsic == TA_INTRINSIC_CONSTRUCT_NATIVE_FRAME, false);
                if (intrinsic == TA_INTRINSIC_CALL_NATIVE || intrinsic == TA_INTRINSIC_CALL_NATIVE_PAIR)
                    return ta_call_native(invocation, intrinsic == TA_INTRINSIC_CALL_NATIVE_PAIR ? 2 : 1, false, false, false);
                if (intrinsic >= TA_INTRINSIC_ERROR_NEW && intrinsic <= TA_INTRINSIC_ERROR_IS_ERROR)
                    return ta_error_operation(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_MODULE_INITIALIZED) return ta_pop(invocation) != 0 ||
                    ta_language_error(invocation, TA_ERROR_REFERENCEERROR, "Module binding is uninitialized");
                if (intrinsic == TA_INTRINSIC_READ_INTRINSIC_BINDING) return ta_read_intrinsic_binding(invocation);
                if (intrinsic == TA_INTRINSIC_CALL_UNARY) return ta_call_unary(invocation);
                if (intrinsic == TA_INTRINSIC_SCRIPT_ENVIRONMENT) return ta_script_environment(invocation);
                if (intrinsic == TA_INTRINSIC_GLOBAL_DECLARE || intrinsic == TA_INTRINSIC_GLOBAL_PUT ||
                    intrinsic == TA_INTRINSIC_INITIALIZE_LEXICAL)
                    return ta_global_binding(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_BUILTIN_FUNCTION) {
                    ta_string_view path;
                    if (!ta_string_view_at(invocation, ta_pop(invocation), &path)) return false;
                    for (size_t i = 1; i < sizeof ta_static_functions / sizeof ta_static_functions[0]; ++i) {
                        if (ta_equals_ascii(path.units, ta_text(ta_static_functions[i].path)))
                            return ta_push_slot(invocation, ta_pack_value(TA_NATIVE, ta_static_functions[i].id));
                    }
                    return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                }
                if (intrinsic == TA_INTRINSIC_ARRAY_PROTOTYPE) return ta_array_prototype(invocation);
                if (intrinsic == TA_INTRINSIC_REGEXP_NEW) return ta_regexp_object(invocation);
                if (intrinsic == TA_INTRINSIC_REGEXP_PROTOTYPE) return ta_regexp_prototype(invocation);
                if (intrinsic == TA_INTRINSIC_REGEXP_UNCOMPILED) return ta_runtime_error(invocation, TA_TINYSCRIPT_UNSUPPORTED);
                if (intrinsic == TA_INTRINSIC_REGEXP_DESCRIPTOR) {
                    ta_binary64 value = invocation->values[--invocation->value_count];
                    ta_object *entry = ta_tag_kind(value.bits) == TA_RECORD ? ta_object_at(invocation, (uint32_t)value.bits, TA_OBJECT_RECORD) : NULL;
                    if (!entry || entry->kind != TA_OBJECT_RECORD || !entry->value.ordinary.regexp)
                        return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Expected a RegExp receiver");
                    return ta_push(invocation, entry->value.ordinary.regexp);
                }
                if (intrinsic == TA_INTRINSIC_NUMBER_PROTOTYPE || intrinsic == TA_INTRINSIC_BIGINT_PROTOTYPE)
                    return ta_get_primitive_prototype(invocation, intrinsic == TA_INTRINSIC_NUMBER_PROTOTYPE ? TA_NUMBER : TA_BIGINT);
                if (intrinsic == TA_INTRINSIC_REQUIRE_CONSTRUCTOR) {
                    ta_binary64 target = invocation->values[invocation->value_count - 1];
                    return ta_require_constructor(invocation, target);
                }
                if (intrinsic == TA_INTRINSIC_CONSTRUCT_RECEIVER || intrinsic == TA_INTRINSIC_CONSTRUCT_WITH_TARGET) {
                    ta_binary64 target = invocation->values[--invocation->value_count];
                    ta_binary64 callee_value = intrinsic == TA_INTRINSIC_CONSTRUCT_RECEIVER ? target :
                                               invocation->values[--invocation->value_count];
                    return ta_construct_receiver(invocation, callee_value, target);
                }
                if (intrinsic == TA_INTRINSIC_CONSTRUCT_RESULT) {
                    ta_binary64 result = invocation->values[--invocation->value_count];
                    ta_binary64 receiver = invocation->values[--invocation->value_count];
                    return ta_push_slot(invocation, ta_object_type(ta_tag_kind(result.bits)) ? result : receiver);
                }
                if (intrinsic == TA_INTRINSIC_OBJECT_BOX) {
                    uint32_t mode = (uint32_t)(int32_t)ta_pop(invocation);
                    return ta_box_object(invocation, invocation->values[--invocation->value_count], mode);
                }
                if (intrinsic == TA_INTRINSIC_STRING_PROTOTYPE) return ta_get_primitive_prototype(invocation, TA_STRING);
                if (intrinsic == TA_INTRINSIC_INSTANCE_METHOD) return ta_instance_method(invocation);
                if (intrinsic == TA_INTRINSIC_ORDINARY_INSTANCE) return ta_ordinary_instance(invocation);
                if (intrinsic == TA_INTRINSIC_REQUIRE_OBJECT)
                    return ta_object_type(ta_tag_kind(invocation->values[invocation->value_count - 1].bits)) ||
                        ta_language_error(invocation, TA_ERROR_TYPEERROR, "Iterator result must be an object");
                if (intrinsic == TA_INTRINSIC_ITERATOR_FALLBACK)
                    return ta_language_error(invocation, TA_ERROR_TYPEERROR, "Value is not iterable");
                if (intrinsic == TA_INTRINSIC_CONSTRUCTOR_ORIGINAL) return ta_constructor_original(invocation);
                if (intrinsic == TA_INTRINSIC_MATH_ORIGINAL) return ta_math_original(invocation);
                if (intrinsic == TA_INTRINSIC_GLOBAL_OBJECT) return ta_global_object(invocation);
                if (intrinsic == TA_INTRINSIC_OBJECT_SPREAD) return ta_object_spread(invocation);
                if (intrinsic == TA_INTRINSIC_ASSIGN_SOURCE) {
                    ta_binary64 source = invocation->values[--invocation->value_count];
                    uint32_t destination = (uint32_t)(int32_t)ta_pop(invocation);
                    return ta_tag_kind(source.bits) == TA_NULL || ta_tag_kind(source.bits) == TA_VOID ||
                        ta_visit_source_keys(invocation, source, TA_VISIT_ASSIGN_KEYS, destination);
                }
                if (intrinsic == TA_INTRINSIC_APPLY_STAGED_PROPERTIES) return ta_apply_staged_properties(invocation);
                if (intrinsic == TA_INTRINSIC_APPLY_DESCRIPTOR) return ta_finish_descriptor(invocation);
                if (intrinsic == TA_INTRINSIC_CLASS_EXTENDS) return ta_link_class(invocation);
                if (intrinsic == TA_INTRINSIC_SUPER_CONSTRUCTOR) return ta_super_constructor(invocation);
                if (intrinsic == TA_INTRINSIC_BIND_SUPER || intrinsic == TA_INTRINSIC_DERIVED_RESULT)
                    return ta_derived_receiver(invocation, intrinsic == TA_INTRINSIC_BIND_SUPER);
                if (intrinsic == TA_INTRINSIC_FUNCTION_NAME) {
                    ta_binary64 name = invocation->values[--invocation->value_count];
                    double ref = ta_pop(invocation);
                    return ta_name_new_function(invocation, ta_pack_value(TA_FUNCTION, ref), name, 0) && ta_push(invocation, ref);
                }
                if (intrinsic == TA_INTRINSIC_FIELD_REGISTER) return ta_register_class_field(invocation);
                if (intrinsic == TA_INTRINSIC_FIELD_DEFINE) return ta_define_public_field(invocation);
                if (intrinsic == TA_INTRINSIC_CLASS_METHOD) return ta_define_class_method(invocation);
                if (intrinsic == TA_INTRINSIC_OBJECT_DEFINE_NAMED || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD || (intrinsic >= TA_INTRINSIC_OBJECT_LITERAL && intrinsic <= TA_INTRINSIC_PROPERTY_NAME)) return ta_literal_operation(invocation, intrinsic);
                if (intrinsic >= TA_INTRINSIC_OBJECT_CREATE && intrinsic <= TA_INTRINSIC_OBJECT_SET_PROTOTYPE) return ta_record_operation(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_SHAPE_WRITE) {
                    ta_binary64 value = invocation->values[--invocation->value_count];
                    uint32_t slot = (uint32_t)(int32_t)ta_pop(invocation);
                    int32_t name = (int32_t)ta_pop(invocation);
                    ta_binary64 receiver = invocation->values[invocation->value_count - 1];
                    if (ta_tag_kind(receiver.bits) == TA_RECORD && (uint32_t)receiver.bits != invocation->global_object) {
                        ta_record *record = ta_record_at(invocation, (uint32_t)receiver.bits);
                        uint64_t *field = record ? ta_guarded_own_slot(record, slot, name, true) : NULL;
                        if (field) {
                            *field = value.bits;
                            ta_invalidate_fields(invocation);
                            invocation->values[invocation->value_count - 1] = value;
                            return true;
                        }
                    }
                    return ta_push_slot(invocation, ta_pack_value(TA_STRING, name)) && ta_push_slot(invocation, value) &&
                        ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_WRITE, NULL);
                }
                if (intrinsic == TA_INTRINSIC_SHAPE_READ || intrinsic == TA_INTRINSIC_OBJECT_READ_FIELD || intrinsic == TA_INTRINSIC_VALUE_READ_FIELD) {
                    bool hinted = intrinsic == TA_INTRINSIC_SHAPE_READ;
                    bool tagged = intrinsic != TA_INTRINSIC_OBJECT_READ_FIELD;
                    uint32_t slot = hinted ? (uint32_t)(int32_t)ta_pop(invocation) : 0;
                    int32_t name = (int32_t)ta_pop(invocation);
                    ta_binary64 receiver = invocation->values[invocation->value_count - 1];
                    if (tagged && ta_tag_kind(receiver.bits) != TA_RECORD)
                        return ta_push_slot(invocation, ta_pack_value(TA_STRING, name)) && ta_vm_property_on(invocation, TA_INTRINSIC_PROPERTY_READ, NULL);
                    --invocation->value_count;
                    uint32_t ref = tagged ? (uint32_t)receiver.bits : (uint32_t)(int32_t)receiver.number;
                    ta_field_read read = {.name = name, .object = ref};
                    if (hinted) {
                        ta_record *record = ta_record_at(invocation, ref);
                        uint64_t *field = record ? ta_guarded_own_slot(record, slot, name, false) : NULL;
                        if (field) return ta_push_slot(invocation, (ta_binary64){.bits = *field});
                    }
                    if (!ta_read_field(invocation, &read)) return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                    if (!ta_push_slot(invocation, (ta_binary64){.bits = read.value})) return false;
                    if (ta_tag_kind(read.value) != TA_ACCESSOR) return true;
                    ta_accessor_call call = {0};
                    return ta_get_plan(invocation, ta_pack_value(TA_RECORD, ref), &call) && ta_complete_access(invocation, &call);
                }
                if (intrinsic == TA_INTRINSIC_BUILTIN_OVERRIDE) return ta_builtin_override(invocation);
                if (intrinsic == TA_INTRINSIC_ARRAY_LOOKUP_METHOD) return ta_vm_property_on(invocation, intrinsic, NULL);
                if (intrinsic == TA_INTRINSIC_OBJECT_HAS_OWN) {
                    ta_binary64 name = invocation->values[--invocation->value_count];
                    ta_binary64 receiver = invocation->values[--invocation->value_count];
                    return ta_own_test(invocation, TA_NATIVE_STATIC_OBJECT_HASOWN, (ta_property_query){receiver, name});
                }
                if (intrinsic == TA_INTRINSIC_PROPERTY_DELETE) {
                    bool strict = ta_pop(invocation) != 0;
                    ta_binary64 name = invocation->values[--invocation->value_count];
                    ta_binary64 receiver = invocation->values[--invocation->value_count];
                    return ta_delete_property(invocation, (ta_property_query){receiver, name}, strict);
                }
                if (intrinsic >= TA_INTRINSIC_PROPERTY_READ && intrinsic <= TA_INTRINSIC_PROPERTY_HAS) return ta_vm_property_on(invocation, intrinsic, NULL);
                if (intrinsic == TA_INTRINSIC_NUMBER_CASE_INDEX) {
                    double lower = ta_pop(invocation), value = ta_pop(invocation);
                    return ta_push(invocation, ta_number_case_index(value, lower));
                }
                if (intrinsic == TA_INTRINSIC_NUMBER_INT32) return ta_push(invocation, (int32_t)ta_number_word(ta_pop(invocation)));
                if (intrinsic == TA_INTRINSIC_VALUE_BIT_NOT) {
                    ta_binary64 operand = invocation->values[--invocation->value_count];
                    return ta_to_numeric(invocation, &operand) && ta_value_bits(invocation, operand, operand, TA_BITWISE_NOT);
                }
                if (intrinsic == TA_INTRINSIC_VALUE_NEGATE) return ta_value_negate(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_UPDATE) return ta_value_update(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_RELATIONAL) return ta_value_relational(invocation);
                if (intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N || intrinsic == TA_INTRINSIC_BIGINT_AS_UINT_N)
                    return ta_bigint_width(invocation, intrinsic == TA_INTRINSIC_BIGINT_AS_INT_N);
                if (intrinsic == TA_INTRINSIC_VALUE_ARITHMETIC) return ta_value_arithmetic(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_ADD) return ta_value_add(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_TO_STRING) return ta_value_string(invocation, invocation->values[--invocation->value_count]);
                if (intrinsic == TA_INTRINSIC_STRING_CODE_UNIT) {
                    uint32_t index = (uint32_t)(int32_t)ta_pop(invocation);
                    ta_string_view view;
                    if (!ta_string_view_at(invocation, ta_pop(invocation), &view) || index >= view.units.length / 2)
                        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                    const uint8_t *unit = view.units.data + (size_t)index * 2;
                    return ta_push(invocation, unit[0] | ((uint32_t)unit[1] << 8));
                }
                if (intrinsic == TA_INTRINSIC_JSON_PARSE) return ta_parse_json(invocation);
                if (intrinsic == TA_INTRINSIC_JSON_STRINGIFY) return ta_stringify_json(invocation);
                if (intrinsic == TA_INTRINSIC_STRING_COERCE) {
                    ta_binary64 value = invocation->values[--invocation->value_count];
                    return ta_tag_kind(value.bits) == TA_SYMBOL ? ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP) :
                        ta_value_string(invocation, value);
                }
                if (intrinsic == TA_INTRINSIC_STRING_ITER_ELEMENT) return ta_string_iter_element(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_TYPEOF) {
                    unsigned name = ta_type_name(ta_tag_kind(invocation->values[--invocation->value_count].bits));
                    return name == TA_NAME_COUNT ? ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP) :
                        ta_push(invocation, TA_NAME_REFERENCE + (int32_t)name);
                }
                if (intrinsic == TA_INTRINSIC_VALUE_NUMBER) {
                    ta_binary64 *slot = &invocation->values[invocation->value_count - 1];
                    *slot = ta_pack_value(TA_NUMBER, slot->number);
                    return true;
                }
                if (intrinsic == TA_INTRINSIC_VALUE_LOOSE_EQUAL) return ta_loose_equal(invocation);
                if (intrinsic == TA_INTRINSIC_VALUE_TRUTH || intrinsic == TA_INTRINSIC_VALUE_EQUAL)
                    return ta_value_test(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_NUMBER_REMAINDER || intrinsic == TA_INTRINSIC_NUMBER_POWER) {
                    double right = ta_pop(invocation);
                    double *left = &invocation->values[invocation->value_count - 1].number;
                    *left = intrinsic == TA_INTRINSIC_NUMBER_POWER ? ta_number_power(*left, right) : ta_number_remainder(*left, right);
                    return true;
                }
                if ((intrinsic >= TA_INTRINSIC_STRING_REPEAT && intrinsic <= TA_INTRINSIC_STRING_PAD_END) ||
                    (intrinsic >= TA_INTRINSIC_STRING_AT && intrinsic <= TA_INTRINSIC_STRING_TO_WELL_FORMED) ||
                    intrinsic == TA_INTRINSIC_STRING_CHAR_AT || intrinsic == TA_INTRINSIC_STRING_CHAR_CODE_AT)
                    return ta_apply_text_method(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_STRING_EQUAL || intrinsic == TA_INTRINSIC_STRING_CONCAT ||
                    intrinsic == TA_INTRINSIC_STRING_LENGTH) return ta_string_operation(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_RESUME_KIND) return ta_push(invocation, invocation->resume_kind);
                if (intrinsic == TA_INTRINSIC_GENERATOR_COMPLETE) return ta_generator_complete(invocation);
                if (intrinsic >= TA_INTRINSIC_SET_NEW && intrinsic <= TA_INTRINSIC_SET_FROM_STRING)
                    return ta_set_instruction(invocation, intrinsic);
                if (intrinsic >= TA_INTRINSIC_BIGINT_FROM_NUMBER && intrinsic <= TA_INTRINSIC_BIGINT_TO_NUMBER)
                    return ta_convert_bigint(invocation, intrinsic);
                if (intrinsic == TA_INTRINSIC_STRING_TO_NUMBER) {
                    ta_string_view text;
                    if (!ta_string_view_at(invocation, ta_pop(invocation), &text))
                        return ta_runtime_error(invocation, TA_TINYSCRIPT_TRAP);
                    double value;
                    if (!ta_parse_number(text.units, TA_NUMBER_STRING, &value)) value = ta_binary64_nan();
                    return ta_push(invocation, value);
                }
                if (intrinsic == TA_INTRINSIC_HOST_REQUEST) return ta_host_request(invocation);
                return ta_effect(invocation, intrinsic);
            }
            if (!ta_start_frame(invocation, &invocation->module->functions[callee])) {
                invocation->status = TA_TINYSCRIPT_LIMIT;
                return false;
            }
            break;
        }
        default: return ta_step_f32(invocation, operation);
    }
    return true;
}

static bool ta_value_registers(ta_tinyscript_invocation *state, ta_binary64 *registers, const ta_numeric_block *block)
{
    for (uint32_t i = 0; i < block->count; ++i) {
        ta_register_op op = block->operations[i];
        double left = registers[op.left].number;
        double right = registers[op.right].number;
        switch (op.opcode) {
            case TA_REG_INTRINSIC_BINDING: {
                uint32_t id = (uint32_t)(int32_t)left;
                if (state->global_object || state->script_environment || id >= TA_NATIVE_COUNT || !ta_initial_binding[id]) return false;
                registers[op.destination] = ta_pack_value(TA_NATIVE, id);
                continue;
            }
            case TA_REG_CALL_UNARY:
                if (!ta_identity_conversion(registers[op.left], registers[op.right])) return false;
                registers[op.destination] = registers[op.right];
                continue;
            case TA_REG_VALUE_ADD:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER || ta_tag_kind(registers[op.right].bits) != TA_NUMBER)
                    return false;
                registers[op.destination] = ta_pack_value(TA_NUMBER, left + right);
                continue;
            case TA_REG_ARRAY_WRITE: {
                ta_array *array = ta_array_at(state, left);
                if (!array || !array->elements.dense || !(right >= 0 && right < array->elements.size) ||
                    (uint32_t)right != right) return false;
                array->elements.values[(uint32_t)right] = registers[block->write_operand].bits;
                registers[op.destination] = registers[block->write_operand];
                continue;
            }
            case TA_OP_I64_EQ:
                registers[op.destination].number = registers[op.left].bits == registers[op.right].bits;
                continue;
            case TA_REG_ITER_STEP: {
                const ta_object *obj = ta_iterator_object(state, left);
                if (!obj || obj->value.iterator->mode == TA_ITER_ENTRIES || obj->value.iterator->source == TA_STRING) return false;
                ta_iterator *it = obj->value.iterator;
                if (!ta_iterator_advance(state, it)) return false;
                registers[op.destination].bits = it->done ? ta_tag_prefix(0) : it->current;
                continue;
            }
            case TA_REG_FIELD_READ: case TA_REG_VALUE_FIELD_READ: {
                uint32_t ref;
                if (op.opcode == TA_REG_VALUE_FIELD_READ) {
                    if (ta_tag_kind(registers[op.left].bits) != TA_RECORD) return false;
                    ref = (uint32_t)registers[op.left].bits;
                } else ref = (uint32_t)(int32_t)left;
                ta_field_read read = {.object = ref, .name = (int32_t)right};
                if (!ta_read_field(state, &read) || ta_tag_kind(read.value) == TA_ACCESSOR) return false;
                registers[op.destination].bits = read.value;
                continue;
            }
            case TA_REG_MAP_GET: case TA_REG_MAP_HAS: {
                const ta_ordered_table *map = ta_table_at(state, left, TA_MAP);
                if (!map) return false;
                ta_binary64 tagged = registers[op.right];
                ta_key key = {.type = ta_tag_kind(tagged.bits), .value = ta_unpack_scalar(tagged)};
                if (!ta_make_key(state, &key)) return false;
                uint64_t value = ta_tag_prefix(TA_VOID);
                bool present = ta_map_get(map, &key, &value);
                if (op.opcode == TA_REG_MAP_HAS) registers[op.destination].number = present;
                else registers[op.destination].bits = value;
                continue;
            }
            case TA_REG_SELECT: {
                const uint8_t *alternatives = (const uint8_t *)(block->operations + block->count);
                registers[op.destination] = registers[left != 0 ? op.right : alternatives[i]];
                continue;
            }
            case TA_REG_ARRAY_NUMBER: case TA_REG_ARRAY_READ: {
                const ta_array *array = ta_array_at(state, left);
                if (!array) return false;
                ta_binary64 value = {.bits = ta_array_element(state, array, right)};
                if (ta_tag_kind(value.bits) == TA_ACCESSOR) return false;
                if (op.opcode == TA_REG_ARRAY_NUMBER && ta_tag_kind(value.bits) != TA_NUMBER) return false;
                registers[op.destination] = value;
                continue;
            }
            case TA_REG_TO_NUMBER:
                if (ta_tag_kind(registers[op.left].bits) != TA_NUMBER) return false;
                registers[op.destination] = registers[op.left];
                continue;
            case TA_REG_TO_INT32: registers[op.destination].number = ta_integer_value(ta_number_word(left)); continue;
            case TA_OP_I32_CLZ: registers[op.destination].number = ta_integer_count(op.opcode, ta_integer_bits(left)); continue;
            case TA_OP_I32_MUL: registers[op.destination].number = ta_integer_value(ta_integer_bits(left) * ta_integer_bits(right)); continue;
            case TA_REG_LOOKUP_RETURN: {
                if (state->frame_count == TA_FRAME_DEPTH) return false;
                const ta_prepared_function *fn = &state->module->functions[(uint32_t)right];
                const ta_instruction *table = &fn->instructions[fn->return_table];
                double key = fn->type->arguments[0] == TA_NUMBER ?
                    ta_number_case_index(left, table[-2].number) : left;
                uint32_t index = ta_integer_bits(key);
                uint32_t target = table->jumps[index < table->argument ? index : table->argument].target;
                registers[op.destination].bits = fn->instructions[target].bits;
                continue;
            }
            case TA_REG_CASE_INDEX: registers[op.destination].number = ta_number_case_index(left, right); continue;
            case TA_REG_REMAINDER: registers[op.destination].number = ta_number_remainder(left, right); continue;
            case TA_REG_BOX_NUMBER: registers[op.destination] = ta_pack_value(TA_NUMBER, left); continue;
            case TA_REG_DEFAULT: {
                uint64_t word = registers[op.left].bits;
                registers[op.destination] = word == ta_tag_prefix(TA_VOID) || word == ta_tag_prefix(TA_NULL)
                    ? registers[op.right] : registers[op.left];
                continue;
            }
            case TA_OP_LOCAL_GET: registers[op.destination] = registers[op.left]; continue;
            case TA_OP_I32_EQZ: registers[op.destination].number = left == 0; continue;
            case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST:
                registers[op.destination].number = ta_round_integral(op.opcode, left); continue;
            case TA_OP_F64_NEG: registers[op.destination].number = -left; continue;
            case TA_OP_F64_MIN: case TA_OP_F64_MAX:
                registers[op.destination].number = ta_extremum(op.opcode, left, right);
                continue;
            default: registers[op.destination].number = ta_arithmetic(op.opcode, left, right); continue;
        }
    }
    return true;
}

static uint64_t ta_run_blocks(ta_tinyscript_invocation *state, ta_frame *frame, uint64_t budget)
{
    const ta_numeric_block *const *blocks = frame->function->blocks;
    ta_binary64 *registers = frame->locals;
    uint32_t pc = frame->position;
    uint64_t remaining = budget;
    const ta_numeric_block *block;
    while ((block = blocks[pc]) != NULL && block->cost <= remaining) {
        if (block->extended) {
            if (!ta_value_registers(state, registers, block)) break;
            if (block->taken == TA_TABLE_TARGET) {
                const ta_instruction *table = &frame->function->instructions[block->next];
                uint32_t index = ta_integer_bits(registers[block->condition].number);
                pc = table->jumps[index < table->argument ? index : table->argument].target;
                remaining -= block->cost;
                continue;
            }
        } else {
            for (uint32_t i = 0; i < block->count; ++i) {
                ta_register_op op = block->operations[i];
                double left = registers[op.left].number;
                double right = registers[op.right].number;
                double value;
                switch (op.opcode) {
                    case TA_OP_LOCAL_GET: registers[op.destination] = registers[op.left]; continue;
                    case TA_OP_I32_EQZ: value = left == 0; break;
                    case TA_OP_F64_CEIL: case TA_OP_F64_FLOOR: case TA_OP_F64_TRUNC: case TA_OP_F64_NEAREST:
                        value = ta_round_integral(op.opcode, left); break;
                    case TA_OP_F64_NEG: value = -left; break;
                    case TA_OP_F64_MIN: case TA_OP_F64_MAX: value = ta_extremum(op.opcode, left, right); break;
                    default: value = ta_arithmetic(op.opcode, left, right); break;
                }
                registers[op.destination].number = value;
            }
        }
        remaining -= block->cost;
        pc = block->next;
        if (block->taken != TA_NO_TARGET && (registers[block->condition].number == 0) == block->branch_on_zero)
            pc = block->taken;
    }
    frame->position = pc;
    return budget - remaining;
}

static bool ta_collect_paused(ta_tinyscript_invocation *state, ta_buffer scratch, ta_tinyscript_collection *result)
{
    ta_heap heap = {.payload = state->managed, .end = state->objects, .count = state->object_count,
        .free_head = state->free_head, .root = state->root, .symbols = state->symbols};
    ta_heap_trace trace;
    if (!ta_heap_begin(&trace, heap, scratch)) return false;
    if (state->function_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->function_prototype));
    if (state->function_registry) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->function_registry));
    for (unsigned i = 1; i < TA_CTOR_COUNT; ++i)
        if (state->constructor_properties[i]) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->constructor_properties[i]));
    if (state->iterator_base) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->iterator_base));
    for (unsigned i = 0; i < 4; ++i)
        if (state->iterator_species[i]) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->iterator_species[i]));
    if (state->array_prototype) ta_heap_root(&trace, ta_pack_value(TA_ARRAY, state->array_prototype));
    if (state->bigint_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->bigint_prototype));
    if (state->math_object) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->math_object));
    if (state->regexp_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->regexp_prototype));
    if (state->symbol_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->symbol_prototype));
    if (state->boolean_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->boolean_prototype));
    if (state->number_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->number_prototype));
    if (state->string_prototype) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->string_prototype));
    if (state->global_object) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->global_object));
    if (state->script_environment) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->script_environment));
    for (unsigned i = 1; i < TA_ERROR_COUNT; ++i)
        if (state->error_prototypes[i]) ta_heap_root(&trace, ta_pack_value(TA_RECORD, state->error_prototypes[i]));
    if (state->module->explicit_abi && state->module->mutable_globals) {
        for (uint32_t i = 0; i < state->module->global_count; ++i) {
            const ta_global *g = &state->module->globals[i];
            if (g->slot && (g->type == TA_I64 || g->type == TA_BOOLEAN)) ta_heap_root(&trace, state->globals[g->slot - 1]);
        }
    }
    for (uint32_t i = 0; i < state->slot_count; ++i)
        if (ta_tag_kind(state->slots[i].bits) != TA_NUMBER) ta_heap_root(&trace, state->slots[i]);
    for (uint32_t id = state->kept_head; id && id != UINT32_MAX; id = state->objects[-(ptrdiff_t)id].kept_next)
        ta_heap_root(&trace, (ta_binary64){.number = id});
    for (uint32_t i = 0; i < state->frame_count; ++i) {
        const ta_frame *frame = &state->frames[i];
        for (uint32_t j = 0; j < frame->function->local_count; ++j) ta_heap_root(&trace, frame->locals[j]);
    }
    for (uint32_t i = 0; i < state->value_count; ++i) ta_heap_root(&trace, state->values[i]);
    if (ta_tagged_yield(state) || ((state->status == TA_TINYSCRIPT_DONE || state->status == TA_TINYSCRIPT_THROWN) && state->effect.has_result && state->result_type != TA_I64)) {
        ta_binary64 terminal = ta_terminal_value(state);
        if (ta_tag_kind(terminal.bits) != TA_NUMBER) ta_heap_root(&trace, terminal);
    }
    if (!ta_heap_compact(&trace)) return false;
    if (state->has_layouts) {
        ta_zero(state->layout_buckets, sizeof state->layout_buckets);
        state->has_layouts = false;
        for (uint32_t i = 0; i < trace.count; ++i) {
            ta_object *obj = trace.heap.end - trace.live[i];
            if (obj->kind != TA_OBJECT_LAYOUT) continue;
            ta_record_shape *layout = obj->value.shape;
            uint32_t bucket = ta_layout_bucket(layout->parent, (uint32_t)(int32_t)layout->keys[layout->count - 1].value);
            layout->bucket_next = state->layout_buckets[bucket];
            state->layout_buckets[bucket] = layout->identity;
            state->has_layouts = true;
        }
    }
    ta_zero(state->layout_fields, sizeof state->layout_fields);
    state->iterator_result_layout = 0;
    state->managed = trace.heap.payload;
    state->object_count = trace.heap.count;
    state->free_head = trace.heap.free_head;
    state->root = trace.heap.root;
    state->symbols = trace.heap.symbols;
    ta_invalidate_fields(state);
    *result = (ta_tinyscript_collection){
        .before_bytes = heap.payload.used + heap.count * sizeof(ta_object),
        .after_bytes = state->managed.used + state->object_count * sizeof(ta_object),
        .live_handles = trace.count};
    return true;
}

ta_tinyscript_status ta_tinyscript_end_job(ta_tinyscript_invocation *state)
{
    if (!state || (state->status != TA_TINYSCRIPT_SUSPENDED && state->status != TA_TINYSCRIPT_DONE &&
                   state->status != TA_TINYSCRIPT_THROWN)) return TA_TINYSCRIPT_INVALID;
    uint32_t id = state->kept_head;
    while (id && id != UINT32_MAX) {
        ta_object *object = state->objects - id;
        id = object->kept_next;
        object->kept_next = 0;
    }
    state->kept_head = 0;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_collect(ta_tinyscript_invocation *state, ta_tinyscript_buffer scratch,
                                           ta_tinyscript_collection *result)
{
    if (!state || !scratch.data || !result ||
        (state->status != TA_TINYSCRIPT_YIELD && state->status != TA_TINYSCRIPT_EFFECT &&
         state->status != TA_TINYSCRIPT_SUSPENDED && !ta_between_calls(state)))
        return TA_TINYSCRIPT_INVALID;
    uintptr_t start = (uintptr_t)scratch.data;
    if (scratch.capacity > UINTPTR_MAX - start ||
        (start < (uintptr_t)state->workspace_end && (uintptr_t)state < start + scratch.capacity))
        return TA_TINYSCRIPT_INVALID;
    return ta_collect_paused(state, scratch, result) ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_LIMIT;
}

ta_tinyscript_status ta_tinyscript_run(ta_tinyscript_invocation *invocation, uint64_t fuel,
                                      ta_tinyscript_outcome *outcome)
{
    if (invocation == NULL || outcome == NULL) return TA_TINYSCRIPT_INVALID;
    uint64_t spent = 0;
    if (invocation->status == TA_TINYSCRIPT_YIELD) {
        for (; spent < fuel;) {
            ta_frame *frame = &invocation->frames[invocation->frame_count - 1];
            if (frame->function->blocks != NULL && frame->function->blocks[frame->position] != NULL &&
                invocation->value_count < TA_VALUE_DEPTH - TA_REGION_INSTRUCTIONS) {
                spent += ta_run_blocks(invocation, frame, fuel - spent);
                if (spent == fuel) break;
            }
            const ta_instruction *operation = &frame->function->instructions[frame->position++];
            if (operation->packs_word && fuel - spent >= 4 && invocation->value_count <= TA_VALUE_DEPTH - 2) {
                double source = operation->opcode == TA_OP_LOCAL_GET ?
                    frame->locals[operation->argument].number : operation->number;
                invocation->values[invocation->value_count++].bits = ta_integer_bits(source) | operation[2].bits;
                frame->position += 3;
                spent += 4;
                continue;
            }
            ++spent;
            if (!ta_step(invocation, frame, operation) &&
                (!invocation->pending_error || !ta_dispatch_error(invocation))) break;
        }
    }
    *outcome = invocation->effect;
    if (invocation->status == TA_TINYSCRIPT_DONE && ta_wasm_type(invocation->result_type) != invocation->result_type)
        outcome->number = 0; /* The managed reference stays private to this invocation. */
    outcome->instructions = spent;
    return (ta_tinyscript_status)invocation->status;
}

static bool ta_regions_overlap(uintptr_t a, size_t an, uintptr_t b, size_t bn)
{
    return a < b + bn && b < a + an;
}

ta_tinyscript_status ta_tinyscript_set_host_buffers(ta_tinyscript_invocation *realm, ta_buffer packet, ta_buffer scratch)
{
    uintptr_t p = (uintptr_t)packet.data, s = (uintptr_t)scratch.data;
    if (!realm || realm->status == TA_TINYSCRIPT_EFFECT || !p || !s || !packet.capacity || !scratch.capacity ||
        packet.capacity > UINTPTR_MAX - p || scratch.capacity > UINTPTR_MAX - s ||
        ta_regions_overlap(p, packet.capacity, s, scratch.capacity)) return TA_TINYSCRIPT_INVALID;
    uintptr_t base = (uintptr_t)realm;
    size_t bytes = (uintptr_t)realm->workspace_end - base;
    if (ta_regions_overlap(base, bytes, p, packet.capacity) || ta_regions_overlap(base, bytes, s, scratch.capacity))
        return TA_TINYSCRIPT_INVALID;
    realm->host_packet = packet;
    realm->host_scratch = scratch;
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_reply(ta_tinyscript_invocation *invocation, ta_bytes message)
{
    if (!invocation || invocation->status != TA_TINYSCRIPT_EFFECT) return TA_TINYSCRIPT_INVALID;
    uint32_t intrinsic = invocation->pending_intrinsic;
    ta_wire_reply reply;
    if (intrinsic == TA_INTRINSIC_HOST_REQUEST) {
        uint64_t id;
        if (!ta_wire_read_prefix(&message, 3, &id) || id != invocation->next_request - 1 || !message.length)
            return TA_TINYSCRIPT_INVALID;
        if (invocation->value_count == TA_VALUE_DEPTH) return TA_TINYSCRIPT_LIMIT;
        ta_binary64 value;
        ta_tinyscript_status status = ta_import_cbor(invocation, message, invocation->host_scratch, &value);
        if (status != TA_TINYSCRIPT_OK) return status;
        invocation->values[invocation->value_count++] = value;
    } else if (!ta_wire_read_reply(message, &reply) || reply.id != invocation->next_request - 1) {
        return TA_TINYSCRIPT_INVALID;
    } else if (ta_intrinsics[intrinsic].type == TA_INTRINSIC_VOID_TO_NUMBER) {
        double number = reply.value.number;
        if (reply.value.kind != TA_WIRE_NUMBER) return TA_TINYSCRIPT_INVALID;
        if (intrinsic == TA_INTRINSIC_RANDOM_NEXT) {
            if (!(number >= 0 && number < 1)) return TA_TINYSCRIPT_INVALID;
            if (number == 0) number = 0;
        } else if (!(number >= -8640000000000000.0 && number <= 8640000000000000.0) ||
                   (double)(int64_t)number != number) {
            return TA_TINYSCRIPT_INVALID;
        }
        if (!ta_push(invocation, number)) return TA_TINYSCRIPT_LIMIT;
    } else if (reply.value.kind != TA_WIRE_NULL) {
        return TA_TINYSCRIPT_INVALID;
    }
    if (invocation->effect_truth_result) {
        invocation->effect_truth_result = false;
        if (!ta_boolean_result(invocation)) return invocation->status;
    }
    invocation->status = TA_TINYSCRIPT_YIELD;
    invocation->effect = (ta_tinyscript_outcome){0};
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_resume(ta_tinyscript_invocation *invocation,
                                         const ta_tinyscript_resume_request *request)
{
    if (invocation == NULL || request == NULL || invocation->status != TA_TINYSCRIPT_SUSPENDED ||
        invocation->effect.request != request->request || request->kind > TA_TINYSCRIPT_THROW)
        return TA_TINYSCRIPT_INVALID;
    if (request->kind == TA_TINYSCRIPT_NEXT || invocation->pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED || invocation->pending_intrinsic == TA_INTRINSIC_YIELD_GUARDED_VALUE) {
        invocation->resume_kind = request->kind;
        if (!ta_push(invocation, request->number)) return TA_TINYSCRIPT_LIMIT;
        invocation->effect = (ta_tinyscript_outcome){0};
        invocation->status = TA_TINYSCRIPT_YIELD;
    } else {
        invocation->frame_count = 0;
        invocation->value_count = 0;
        invocation->effect = (ta_tinyscript_outcome){.has_result = 1, .number = request->number};
        invocation->result_type = TA_NUMBER; /* Resume requests carry a numeric completion. */
        invocation->status = request->kind == TA_TINYSCRIPT_RETURN ?
            TA_TINYSCRIPT_DONE : TA_TINYSCRIPT_THROWN;
    }
    return TA_TINYSCRIPT_OK;
}

static void ta_disassemble_function(ta_writer *writer, const ta_prepared_function *function, uint32_t index)
{
    ta_write_text(writer, "func ");
    ta_write_decimal(writer, index);
    if (function->name.length != 0) {
        ta_write_text(writer, " ");
        ta_write(writer, function->name);
    }
    ta_write_text(writer, "\n");
    for (uint32_t offset = 0; offset < function->count; ++offset) {
        const ta_instruction *instruction = &function->instructions[offset];
        ta_write_text(writer, "  ");
        ta_write_decimal(writer, offset);
        ta_write_text(writer, "  ");
        ta_write_text(writer, ta_instructions[instruction->opcode].name);
        uint8_t operand = ta_instructions[instruction->opcode].operand;
        if (operand == TA_LABELS) {
            for (uint32_t i = 0; i <= instruction->argument; ++i) {
                ta_write_text(writer, i == instruction->argument ? " default->" : " ->");
                ta_write_decimal(writer, instruction->jumps[i].target);
            }
        } else if (operand == TA_HANDLERS) {
            for (uint32_t i = 0; i < function->handler_count; ++i) {
                const ta_handler *entry = &function->handlers[i];
                if (entry->opening != offset) continue;
                if (entry->tag == TA_NO_TARGET) ta_write_text(writer, " catch_all");
                else { ta_write_text(writer, " catch tag="); ta_write_decimal(writer, entry->tag); }
                ta_write_text(writer, " -> "); ta_write_decimal(writer, entry->target);
            }
        } else if (operand == TA_INDIRECT) {
            ta_write_text(writer, " type=");
            ta_write_decimal(writer, instruction->argument);
            ta_write_text(writer, " table=");
            ta_write_decimal(writer, instruction->table_index);
        } else if (operand == TA_INDEX || operand == TA_MEMORY) {
            ta_write_text(writer, " ");
            ta_write_decimal(writer, instruction->argument);
        } else if (operand == TA_SIGNED) {
            int32_t value = (int32_t)instruction->number;
            ta_write_text(writer, value < 0 ? " -" : " ");
            ta_write_decimal(writer, (uint32_t)(value < 0 ? -(int64_t)value : value));
        } else if (operand == TA_DOUBLE || operand == TA_SINGLE || operand == TA_SIGNED64) {
            /* Render the exact float representation without a hosted formatter. */
            static const char digits[] = "0123456789abcdef";
            uint64_t bits = instruction->bits;
            ta_write_text(writer, " bits=0x");
            for (int shift = operand == TA_SINGLE ? 28 : 60; shift >= 0; shift -= 4)
                ta_write_byte(writer, (uint8_t)digits[(bits >> shift) & 15]);
        }
        if (instruction->target != TA_NO_TARGET) {
            ta_write_text(writer, " -> ");
            ta_write_decimal(writer, instruction->target);
        }
        ta_write_text(writer, "\n");
    }
}

ta_tinyscript_status ta_tinyscript_disassemble(const ta_tinyscript_module *module,
                                              ta_tinyscript_buffer *output)
{
    if (module == NULL || output == NULL || output->data == NULL) return TA_TINYSCRIPT_INVALID;
    output->length = 0;
    ta_writer writer = {output, false};
    for (uint32_t index = 0; index < module->function_count; ++index)
        ta_disassemble_function(&writer, &module->functions[index], index);
    if (writer.failed) {
        output->length = 0;
        return TA_TINYSCRIPT_LIMIT;
    }
    return TA_TINYSCRIPT_OK;
}
