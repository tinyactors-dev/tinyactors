/* WebAssembly declarations, validation and instruction decoding. */
#include "runtime.h"

/* A value in unreachable code whose type no instruction supplied: it matches any expected type. */
enum { TA_UNKNOWN_TYPE = 0 };

typedef struct {
    uint32_t instruction;
    uint32_t alternative;
    uint32_t base;
    uint8_t result;
    bool unreachable;
} ta_control;

typedef struct { uint32_t merged, original; } ta_wasm_inverse;

/* Borrowed inverse facts live only for this prepare call. Metadata loading never
 * retains executable bodies; inspection reads them from the outer code section. */
typedef struct {
    uint32_t kept, imports, types, globals, tables, elements;
    ta_bytes functions, tags;
    uint32_t function_count, tag_count;
    ta_wasm_inverse *inverse;
    uint32_t inverse_count;
} ta_wasm_relocations;

typedef struct {
    const ta_tinyscript_module *module;
    const ta_wasm_relocations *relocations;
    ta_prepared_function *function;
    ta_instruction *instructions;
    uint8_t *jump_top; /* Temporary destinations grow down in the reserved instruction space. */
    uint8_t values[TA_VALUE_DEPTH];
    ta_control *control;
    uint32_t control_capacity;
    uint32_t value_count;
    uint32_t control_count;
    uint32_t count;
    bool writes_memory; /* The body stores to linear memory. */
} ta_validation;

static bool ta_inverse_offset(uint32_t *index, uint32_t base, uint32_t count)
{
    if (*index < base || *index - base >= count) return false;
    *index -= base;
    return true;
}

static bool ta_inverse_map(uint32_t *index, ta_bytes bytes, uint32_t count)
{
    ta_input map = {bytes, 0, false};
    /* Compatible aliases use the first original index. A merged call cannot
     * distinguish two imports linked to exactly the same runtime function. */
    for (uint32_t i = 0; i < count; ++i)
        if (ta_unsigned(&map) == *index && !map.failed) {
            *index = i;
            return true;
        }
    return false;
}

static bool ta_inverse_function(uint32_t *index, const ta_validation *state)
{
    const ta_wasm_relocations *facts = state->relocations;
    if (!facts) return true;
    uint32_t base = facts->imports + facts->kept;
    if (*index >= base) {
        if (!ta_inverse_offset(index, base, state->module->function_count - state->module->import_count)) return false;
        *index += state->module->import_count;
        return true;
    }
    uint32_t first = 0, end = facts->inverse_count;
    while (first < end) {
        uint32_t middle = first + (end - first) / 2;
        if (facts->inverse[middle].merged < *index) first = middle + 1;
        else end = middle;
    }
    if (first == facts->inverse_count || facts->inverse[first].merged != *index) return false;
    *index = facts->inverse[first].original;
    return true;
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

static bool ta_value_type(uint8_t kind)
{
    return kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_I64 || kind == TA_F32;
}

static bool ta_decode_types(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    module->type_count = ta_unsigned(input);
    if (module->type_count > (input->bytes.length - input->position) / 3) return false;
    module->types = ta_allocate(arena, module->type_count * sizeof *module->types, _Alignof(ta_type));
    if (module->type_count && !module->types) return false;
    for (uint32_t index = 0; index < module->type_count; ++index) {
        ta_type *type = &ta_preparing_types(module)[index];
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
        if (count > TA_LITERAL_FIELDS) return false;
        if (count > 1) {
            ta_bytes lanes = ta_slice(input, count);
            if (input->failed) return false;
            for (uint32_t result = 0; result < count; ++result)
                if (!ta_value_type(lanes.data[result])) return false;
            ta_ir_result_shape *shape = ta_allocate(arena, sizeof *shape + count, _Alignof(ta_ir_result_shape));
            if (shape == NULL) return false;
            shape->count = (uint8_t)count;
            ta_copy(shape->types, lanes.data, count);
            type->result = TA_VOID;
            type->results = shape;
        } else {
            type->result = count ? ta_byte(input) : TA_VOID;
            type->results = NULL;
            if (count && !ta_value_type(type->result)) return false;
        }
    }
    return true;
}

/* The function table, imports then defined functions, in the module's arena: the imports' entries
 * first, then the defined ones appended. The two allocations are adjacent unless the image puts a
 * section between them, which the order of sections rules out; a copy covers the other case. */
static bool ta_reserve_functions(ta_tinyscript_module *module, uint32_t count, ta_arena *arena)
{
    size_t bytes = (size_t)count * sizeof *module->functions;
    /* A declaration of a byte takes a whole record. */
    if (bytes > module->decoding_need) module->decoding_need = bytes;
    ta_prepared_function *table = ta_preparing_functions(module);
    uint32_t kept = module->function_count;
    if (table && (const uint8_t *)(table + kept) == arena->data + arena->used) {
        if (count - kept > (arena->capacity - arena->used) / sizeof *table) return false;
        arena->used += (size_t)(count - kept) * sizeof *table;
    } else {
        if (count > (arena->capacity - arena->used) / sizeof *table) return false;
        table = ta_allocate(arena, bytes, _Alignof(ta_prepared_function));
        if (count && !table) return false;
        if (kept) ta_copy(table, module->functions, (size_t)kept * sizeof *table);
    }
    if (count > kept) ta_zero(table + kept, (size_t)(count - kept) * sizeof *table);
    module->functions = table;
    return true;
}

static bool ta_decode_imports(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (count > TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES + (module->engine_image ? 2u : 0u) ||
        !ta_reserve_functions(module, count, arena)) return false;
    uint32_t hint = 0;
    for (uint32_t entry = 0; entry < count; ++entry) {
        if (!ta_equal(ta_read_name(input), ta_text("tinyscript"))) return false;
        ta_bytes name = ta_read_name(input);
        uint8_t kind = ta_byte(input);
        if (module->engine_image && kind == 2) {
            if (module->memory_declared || !ta_equal(name, ta_text("memory"))) return false;
            uint32_t flags = ta_unsigned(input);
            module->pages = ta_unsigned(input);
            module->maximum_pages = flags == 1 ? ta_unsigned(input) : 65536;
            if (flags > 1 || module->pages > module->maximum_pages || module->maximum_pages > 65536) return false;
            module->memory_declared = true;
            continue;
        }
        if (module->engine_image && kind == 4) {
            if (module->tags || !ta_equal(name, ta_text("exception")) || ta_byte(input) != 0) return false;
            uint32_t index = ta_unsigned(input);
            if (index >= module->type_count || module->types[index].results != NULL ||
                module->types[index].result != TA_VOID || module->types[index].count != 1 ||
                module->types[index].arguments[0] != TA_I64) return false;
            const ta_type **tags = ta_allocate(arena, sizeof *tags, _Alignof(const ta_type *));
            if (!tags) return false;
            tags[0] = &module->types[index];
            module->tags = tags;
            module->tag_count = module->exception_tag = 1;
            continue;
        }
        if (kind != 0 || module->import_count >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS + TA_COMPACT_ARITIES) return false;
        uint32_t index = module->import_count++;
        uint32_t imported_width = 0;
        if (module->engine_image) {
            size_t length = 0;
            while (length < name.length && name.data[length] != '/') ++length;
            if (length < name.length) {
                for (size_t digit = length + 1; digit < name.length; ++digit) {
                    uint8_t value = name.data[digit];
                    if (value < '0' || value > '9' || imported_width > (UINT32_MAX - (uint32_t)(value - '0')) / 10u) return false;
                    imported_width = imported_width * 10u + (uint32_t)(value - '0');
                }
                if (!imported_width) return false;
                name.length = length;
            }
        }
        uint32_t intrinsic = TA_ALL_INTRINSICS;
        if (name.length > 0) {
            uint8_t first = name.data[0];
            for (uint32_t step = 0; step < TA_ALL_INTRINSICS; ++step) {
                uint32_t candidate = hint + step;
                if (candidate >= TA_ALL_INTRINSICS) candidate -= TA_ALL_INTRINSICS;
                if ((uint8_t)ta_intrinsics[candidate].name[0] == first &&
                    ta_equal(name, ta_text(ta_intrinsics[candidate].name))) {
                    intrinsic = candidate;
                    hint = candidate + 1u < TA_ALL_INTRINSICS ? candidate + 1u : 0u;
                    break;
                }
            }
        }
        if (intrinsic == TA_ALL_INTRINSICS) return false;
        module->imports[index] = (uint16_t)intrinsic;
        uint32_t type_index = ta_unsigned(input);
        if (type_index >= module->type_count) return false;
        const ta_type *type = &module->types[type_index];
        if (type->results != NULL || (imported_width && imported_width != type->count)) return false;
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
        ta_preparing_functions(module)[index].type = type;
        ta_preparing_functions(module)[index].name = name;
    }
    module->function_count = module->import_count;
    return true;
}

static bool ta_decode_functions(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    module->function_count = module->import_count;
    /* Each declaration takes at least a byte of the section. */
    if (count > input->bytes.length - input->position || !ta_reserve_functions(module, count + module->import_count, arena))
        return false;
    module->function_count = count + module->import_count;
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        uint32_t type = ta_unsigned(input);
        if (type >= module->type_count) return false;
        const ta_type *signature = &module->types[type];
        /* Private engine dispatch helpers append an i32 selector. Converted
         * listings omit the engine marker but keep those same definitions.
         * Native-image and intrinsic import calling conventions stay unchanged. */
        if (signature->count > TA_MAX_PARAMETERS && (module->native_image ||
            signature->count != TA_MAX_PARAMETERS + 1u || signature->arguments[signature->count - 1u] != TA_BOOLEAN))
            return false;
        ta_preparing_functions(module)[index].type = signature;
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
        ta_funcref_table *table = &ta_preparing_tables(module)[i];
        table->length = size;
        table->slots = NULL;
        if (size) {
            uint32_t *slots = ta_allocate(arena, (size_t)size * sizeof(uint32_t), _Alignof(uint32_t));
            if (slots == NULL) return false;
            ta_zero(slots, (size_t)size * sizeof(uint32_t));
            table->slots = slots;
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
        ta_funcref_table *table = &ta_preparing_tables(module)[index];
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
            ((uint32_t *)(uintptr_t)table->slots)[offset + j] = slot; /* Its slots, which ta_decode_tables allocated. */
        }
    }
    return !input->failed;
}

/* The exports, each function's name in the module's export index: a table of at least twice their
 * count, so a probe ends at an empty slot. */
static bool ta_decode_exports(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (count > module->function_count - module->import_count + 2u) return false; /* Each function once, memory, the tag. */
    uint32_t capacity = 4;
    while (capacity < 2 * (uint64_t)count) capacity *= 2;
    size_t bytes = (size_t)capacity * sizeof(uint32_t);
    if (bytes > module->decoding_need) module->decoding_need = bytes;
    uint32_t *exports = ta_allocate(arena, bytes, _Alignof(uint32_t));
    if (!exports) return false;
    ta_zero(exports, bytes);
    module->export_index = exports;
    module->export_mask = capacity - 1;
    for (uint32_t export_index = 0; export_index < count; ++export_index) {
        ta_bytes name = ta_read_name(input);
        uint8_t kind = ta_byte(input);
        uint32_t index = ta_unsigned(input);
        if (name.length == 0 || ta_find_export(module, name)) return false;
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
        if (module->engine_image && kind == 1 && ta_equal(name, ta_text("tinyscript.table"))) {
            if (index >= module->table_count) return false;
            continue;
        }
        if (kind != 0 || (module->memory_exported && ta_equal(name, ta_text("memory"))))
            return false;
        if (index < module->import_count || index >= module->function_count ||
            module->functions[index].name.length != 0) return false;
        ta_preparing_functions(module)[index].name = name;
        if (module->engine_image && ta_equal(name, ta_text("tinyscript.start"))) module->start_function = index + 1;
        uint32_t slot = ta_export_hash(name) & module->export_mask;
        while (exports[slot]) slot = (slot + 1) & module->export_mask;
        exports[slot] = index + 1;
    }
    return true;
}

static bool ta_push_type(ta_validation *state, uint8_t type)
{
    if (state->value_count == TA_VALUE_DEPTH) return false;
    state->values[state->value_count++] = type;
    return true;
}

/* At the base of an unreachable frame the validator supplies an operand of unknown type. */
static bool ta_take_type(ta_validation *state, uint8_t *type)
{
    const ta_control *control = &state->control[state->control_count - 1];
    if (state->value_count == control->base) {
        if (!control->unreachable) return false;
        *type = TA_UNKNOWN_TYPE;
        return true;
    }
    *type = state->values[--state->value_count];
    return true;
}

static bool ta_pop_type(ta_validation *state, uint8_t type)
{
    uint8_t actual;
    return ta_take_type(state, &actual) && (actual == type || actual == TA_UNKNOWN_TYPE || type == TA_VOID);
}

static bool ta_close_control(ta_validation *state, const ta_control *control)
{
    if (control == &state->control[0] && state->function->type->results != NULL) {
        const ta_ir_result_shape *results = state->function->type->results;
        for (uint32_t index = results->count; index > 0; --index)
            if (!ta_pop_type(state, results->types[index - 1])) return false;
        return state->value_count == control->base;
    }
    return (control->result == TA_VOID || ta_pop_type(state, control->result)) &&
        state->value_count == control->base;
}

static bool ta_control_instruction(ta_validation *state, ta_instruction *instruction)
{
    uint8_t opcode = instruction->opcode;
    ta_control *current = &state->control[state->control_count - 1];
    if (opcode == TA_OP_BLOCK || opcode == TA_OP_LOOP || opcode == TA_OP_IF || opcode == TA_OP_TRY_TABLE) {
        if ((opcode == TA_OP_IF && !ta_pop_type(state, TA_BOOLEAN)) ||
            state->control_count == state->control_capacity)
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
        if (level == 0 && state->function->type->results != NULL) return false;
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
    if (opcode == TA_OP_RETURN) {
        const ta_type *function = state->function->type;
        if (function->results != NULL) {
            for (uint32_t index = function->results->count; index > 0; --index)
                if (!ta_pop_type(state, function->results->types[index - 1])) return false;
        } else if (function->result != TA_VOID && !ta_pop_type(state, function->result)) return false;
    }
    state->value_count = current->base;
    current->unreachable = true;
    return true;
}

static bool ta_validate_call(ta_validation *state, const ta_type *type)
{
    uint32_t count = type->count;
    while (count != 0)
        if (!ta_pop_type(state, type->arguments[--count])) return false;
    if (type->results != NULL) {
        for (uint32_t result = 0; result < type->results->count; ++result)
            if (!ta_push_type(state, type->results->types[result])) return false;
        return true;
    }
    return type->result == TA_VOID || ta_push_type(state, type->result);
}

static bool ta_validate_instruction(ta_validation *state, ta_instruction *instruction)
{
    uint32_t argument = instruction->argument;
    uint8_t opcode = instruction->opcode;
    if (opcode == TA_OP_BULK_MEMORY) {
        if (!state->module->memory_declared || (argument != TA_MEMORY_COPY && argument != TA_MEMORY_FILL)) return false;
        state->writes_memory = true;
        return ta_pop_type(state, TA_BOOLEAN) && ta_pop_type(state, TA_BOOLEAN) && ta_pop_type(state, TA_BOOLEAN);
    }
    if (opcode >= TA_OP_I32_LOAD && opcode <= TA_OP_I64_STORE32) {
        uint8_t lane = ta_memory_ops[opcode - TA_OP_I32_LOAD].lane;
        if (!state->module->memory_declared) return false;
        if (opcode >= TA_OP_I32_STORE) {
            state->writes_memory = true;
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
        case TA_OP_RETURN_CALL:
            if (argument >= state->module->function_count ||
                state->module->functions[argument].type->results != NULL || state->function->type->results != NULL ||
                state->module->functions[argument].type->result != state->function->type->result ||
                !ta_validate_call(state, state->module->functions[argument].type)) return false;
            return ta_control_instruction(state, instruction);
        case TA_OP_RETURN_CALL_INDIRECT:
            if (argument >= state->module->type_count || instruction->table_index >= state->module->table_count ||
                state->module->types[argument].results != NULL || state->function->type->results != NULL ||
                state->module->types[argument].result != state->function->type->result ||
                !ta_pop_type(state, TA_BOOLEAN) || !ta_validate_call(state, &state->module->types[argument])) return false;
            return ta_control_instruction(state, instruction);
        case TA_OP_CALL:
            if (argument >= state->module->function_count) return false;
            return ta_validate_call(state, state->module->functions[argument].type);
        case TA_OP_CALL_INDIRECT:
            return argument < state->module->type_count && instruction->table_index < state->module->table_count &&
                state->module->types[argument].results == NULL &&
                ta_pop_type(state, TA_BOOLEAN) && ta_validate_call(state, &state->module->types[argument]);
        case TA_OP_DROP: return ta_pop_type(state, TA_VOID);
        case TA_OP_SELECT: {
            if (!ta_pop_type(state, TA_BOOLEAN)) return false;
            uint8_t second, first;
            if (!ta_take_type(state, &second) || !ta_take_type(state, &first)) return false;
            if (first != TA_UNKNOWN_TYPE && second != TA_UNKNOWN_TYPE && first != second) return false;
            uint8_t result = first != TA_UNKNOWN_TYPE ? first : second;
            if (result != TA_UNKNOWN_TYPE && !ta_value_type(result)) return false;
            return ta_push_type(state, result);
        }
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
            if (state->relocations && !ta_inverse_map(&tag, state->relocations->tags, state->relocations->tag_count))
                return false;
            if (tag >= state->module->tag_count) return false;
            const ta_type *type = state->module->tags[tag];
            if (type->count > 1) return false; /* Multi-value block labels are not yet decoded. */
            if (type->count) payload = type->arguments[0];
        } else if (kind != 2) return false; /* catch_ref needs an exnref operand. */
        uint32_t depth = ta_unsigned(input);
        if (depth >= state->control_count) return false;
        uint32_t level = state->control_count - depth - 1;
        const ta_control *label = &state->control[level];
        if (level == 0 && state->function->type->results != NULL) return false;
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
        if (level == 0 && state->function->type->results != NULL) return false;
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
    if (opcode != TA_OP_BULK_MEMORY && ta_instructions[opcode].name == NULL) return false;
    ta_instruction instruction = {.opcode = opcode, .target = TA_NO_TARGET};
    if (opcode == TA_OP_BULK_MEMORY) {
        instruction.argument = ta_unsigned(input);
        if (instruction.argument != TA_MEMORY_COPY && instruction.argument != TA_MEMORY_FILL) return false;
        if (ta_unsigned(input) != 0) return false;
        if (instruction.argument == TA_MEMORY_COPY && ta_unsigned(input) != 0) return false;
    }
    uint8_t operand = opcode == TA_OP_BULK_MEMORY ? TA_NONE : ta_instructions[opcode].operand;
    switch (operand) {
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
    if (state->relocations) {
        const ta_wasm_relocations *facts = state->relocations;
        if ((opcode == TA_OP_CALL || opcode == TA_OP_RETURN_CALL) && !ta_inverse_function(&instruction.argument, state))
            return false;
        if (operand == TA_INDIRECT &&
            (!ta_inverse_offset(&instruction.argument, facts->types, state->module->type_count) ||
             !ta_inverse_offset(&instruction.table_index, facts->tables, state->module->table_count))) return false;
        if ((opcode == TA_OP_GLOBAL_GET || opcode == TA_OP_GLOBAL_SET) &&
            !ta_inverse_offset(&instruction.argument, facts->globals, state->module->global_count)) return false;
        if (opcode == TA_OP_THROW && !ta_inverse_map(&instruction.argument, facts->tags, facts->tag_count)) return false;
    }
    if (input->failed || (uint8_t *)(state->instructions + state->count + 1) > state->jump_top ||
        !ta_validate_instruction(state, &instruction)) return false;
    state->instructions[state->count++] = instruction;
    return true;
}

static uint32_t ta_label_destination(const ta_validation *state, uint32_t opening)
{
    if (opening == TA_NO_TARGET) return state->count - 1;
    const ta_instruction *label = &state->instructions[opening];
    return label->opcode == TA_OP_LOOP ? opening + 1 : label->block_end;
}

typedef struct {
    ta_prepared_function *function;
    ta_arena *arena;
    bool expand;
} ta_wasm_locals;

/* Engine metadata needs the frame width, not one byte per local. Only a listing
 * expands the validated runs for instruction validation; engine frames never run
 * in the C executor, and compiled saved frames use their continuation metadata. */
static bool ta_decode_locals(ta_input *input, const ta_wasm_locals *call)
{
    ta_prepared_function *function = call->function;
    size_t start = input->position;
    uint32_t runs = ta_unsigned(input), total = function->type->count;
    if (runs > TA_MAX_LOCALS) return false;
    for (uint32_t run = 0; run < runs; ++run) {
        uint32_t count = ta_unsigned(input);
        if (!ta_value_type(ta_byte(input)) || count > TA_MAX_LOCALS - total) return false;
        total += count;
    }
    if (input->failed) return false;
    function->local_count = function->root_count = function->frame_width = total;
    if (!call->expand) return true;
    uint8_t *types = ta_allocate(call->arena, total ? total : 1, 1);
    if (types == NULL) return false;
    input->position = start;
    function->local_types = types;
    function->local_count = function->type->count;
    function->root_count = function->frame_width = function->local_count;
    ta_copy(types, function->type->arguments, function->type->count);
    runs = ta_unsigned(input);
    for (uint32_t run = 0; run < runs; ++run) {
        uint32_t count = ta_unsigned(input);
        uint8_t type = ta_byte(input);
        while (count-- != 0) types[function->local_count++] = type;
        function->root_count = function->local_count;
        function->frame_width = function->local_count;
    }
    return !input->failed;
}

/* A function body's instructions, after its locals. */
static bool ta_decode_body(ta_input *input, ta_validation *state, ta_arena *arena)
{
    ta_prepared_function *function = state->function;
    size_t capacity = input->bytes.length - input->position;
    if (capacity > UINT32_MAX || capacity > SIZE_MAX / sizeof(ta_instruction)) return false;
    size_t mark = arena->used;
    state->instructions = ta_allocate(arena, capacity * sizeof(ta_instruction), _Alignof(ta_instruction));
    if (state->instructions == NULL) return false;
    state->jump_top = (uint8_t *)(state->instructions + capacity);
    state->control_count = 1;
    state->control[0] = (ta_control){.result = function->type->result};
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
            packed_jumps[j] = dest;
        }
        op->jumps = packed_jumps;
        packed_jumps += (size_t)op->argument + 1;
    }
    if (function->handler_count) {
        ta_handler *packed = (ta_handler *)(void *)packed_jumps;
        ta_copy(packed, function->handlers, function->handler_count * sizeof *packed);
        function->handlers = packed;
        for (uint32_t i = 0; i < function->handler_count; ++i)
            packed[i].target = ta_label_destination(state, packed[i].target);
    }
    arena->used -= (capacity - state->count) * sizeof(ta_instruction) - jump_bytes;
    if (arena->used < mark) return false;
    function->count = state->count;
    function->instructions = state->instructions;
    return input->position == input->bytes.length;
}

typedef struct {
    ta_tinyscript_module *module;
    ta_arena *arena;
    bool metadata, inspection;
    const ta_wasm_relocations *relocations;
} ta_wasm_content;

static bool ta_decode_code(ta_input *input, const ta_wasm_content *content)
{
    ta_tinyscript_module *module = content->module;
    ta_arena *arena = content->arena;
    uint32_t count = ta_unsigned(input);
    if (module->function_count < module->import_count || count != module->function_count - module->import_count)
        return false;
    if (!content->metadata) {
        module->bodies = ta_allocate(arena, (count ? count : 1) * sizeof *module->bodies, _Alignof(ta_bytes));
        if (module->bodies == NULL) return false;
    }
    /* Read locals now; validate listing bodies after all declarations and metadata are known.
     * Ordinary engine loading leaves executable bodies to its WebAssembly host. */
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        uint32_t length = ta_unsigned(input);
        ta_input body = {ta_slice(input, length), 0, false};
        bool expand = !module->engine_image || content->inspection;
        module->decoding_need = expand ? TA_MAX_LOCALS : 0;
        if (input->failed || !ta_decode_locals(&body, &(ta_wasm_locals){
            &ta_preparing_functions(module)[index], arena, expand})) return false;
        if (content->metadata && body.position != body.bytes.length) return false;
        if (module->bodies)
            ta_preparing_bodies(module)[index - module->import_count] = (ta_bytes){body.bytes.data + body.position, length - body.position};
    }
    return true;
}

/* Listing-only WebAssembly: validate and decode every defined function exactly once. */
static bool ta_decode_bodies(const ta_wasm_content *content)
{
    ta_tinyscript_module *module = content->module;
    ta_arena *arena = content->arena;
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        ta_bytes *pending = &ta_preparing_bodies(module)[index - module->import_count];
        ta_input body = {*pending, 0, false};
        ta_validation state = {.module = module, .relocations = content->relocations,
            .function = &ta_preparing_functions(module)[index]};
        /* Every nested control needs at least an opcode and a block type. Its temporary
         * stack lives at the workspace's far end, outside the retained instruction arena.
         * Async state dispatches can legitimately nest hundreds of blocks. */
        size_t controls = pending->length / 2 + 1;
        size_t alignment = _Alignof(ta_control);
        module->decoding_need = SIZE_MAX;
        if (pending->length > UINT32_MAX || pending->length >= SIZE_MAX / sizeof(ta_instruction) ||
            controls > (SIZE_MAX - alignment) / sizeof(ta_control)) return false;
        size_t control_bytes = controls * sizeof(ta_control) + alignment;
        size_t instruction_bytes = (pending->length + 1) * sizeof(ta_instruction);
        if (control_bytes > SIZE_MAX - instruction_bytes) return false;
        module->decoding_need = instruction_bytes + control_bytes;
        if (control_bytes > arena->capacity - arena->used) return false;
        ta_arena decoding = *arena;
        decoding.capacity -= control_bytes;
        ta_arena temporary = {decoding.data + decoding.capacity, control_bytes, 0, NULL};
        state.control = ta_allocate(&temporary, controls * sizeof(ta_control), alignment);
        if (!state.control) return false;
        state.control_capacity = (uint32_t)controls;
        bool decoded = ta_decode_body(&body, &state, &decoding);
        arena->used = decoding.used;
        if (!decoded) return false;
        module->memory_writable |= state.writes_memory;
        *pending = (ta_bytes){0};
    }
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
        ta_preparing_globals(module)[i] = (ta_global){value, writable ? ++module->mutable_globals : 0, type};
    }
    return !input->failed;
}

/* Engine-specific references can precede their declarations. Check them only after all sections
 * are read; the engine, not this metadata loader, validates executable function bodies. */
static bool ta_engine_references(ta_bytes bytes, ta_tinyscript_module *module)
{
    ta_input input = {bytes, 8, false};
    bool shadowed = false, continued = false;
    while (!input.failed && input.position < bytes.length) {
        uint8_t kind = ta_byte(&input);
        uint32_t length = ta_unsigned(&input);
        ta_input section = {ta_slice(&input, length), 0, false};
        if (input.failed) return false;
        if (kind != 0) continue;
        ta_bytes name = ta_read_name(&section);
        bool widths = false;
        if (ta_equal(name, ta_text("tinyscript.shadow"))) {
            if (ta_byte(&section) != 3) {
                module->refused_section = name;
                return false;
            }
            if (shadowed) return false;
            shadowed = true;
            uint32_t global = ta_unsigned(&section);
            if (global >= module->global_count || module->globals[global].type != TA_BOOLEAN || !module->globals[global].slot)
                return false;
        } else if (ta_equal(name, ta_text("tinyscript.continuations"))) {
            uint8_t version = ta_byte(&section);
            if (version != 3) {
                module->refused_section = name;
                return false;
            }
            if (continued) return false;
            widths = true;
            continued = true;
            uint32_t slot = ta_unsigned(&section);
            if (!module->table_count || slot >= module->tables[0].length || module->tables[0].slots[slot]) return false;
        } else continue;
        uint32_t count = ta_unsigned(&section), previous = module->import_count;
        if (count > module->function_count - module->import_count) return false;
        for (uint32_t i = 0; i < count; ++i) {
            uint32_t function = ta_unsigned(&section);
            if (function < previous || function >= module->function_count) return false;
            previous = function + 1u;
            if (widths) {
                uint32_t width = ta_unsigned(&section);
                ta_prepared_function *prepared = &ta_preparing_functions(module)[function];
                if (prepared->type->results != NULL || section.failed || width < prepared->type->count || width > TA_MAX_LOCALS)
                    return false;
                prepared->root_count = prepared->frame_width = prepared->suspended_width = width;
                prepared->continuation = TA_CONTINUATION_COMPILED;
            }
        }
        if (section.failed || section.position != section.bytes.length) return false;
    }
    return !input.failed;
}

/* A private multi-result entry is direct-call only: it may not be exported, addressed by a
 * table, started, or named as one of the runtime's dispatch drivers. */
static bool ta_wasm_private_results(const ta_tinyscript_module *module)
{
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        const ta_prepared_function *function = &module->functions[index];
        if (function->type->results == NULL) continue;
        uint32_t one_based = index + 1u;
        if (function->name.length != 0 || module->start_function == one_based ||
            module->dispatch == one_based || module->definition_driver == one_based ||
            module->own_value_driver == one_based || module->iterable_driver == one_based) return false;
        for (uint32_t table = 0; table < module->table_count; ++table) {
            const ta_funcref_table *slots = &module->tables[table];
            for (uint32_t slot = 0; slot < slots->length; ++slot)
                if (slots->slots[slot] == one_based) return false;
        }
    }
    return true;
}

static bool ta_decode_wasm_sections(ta_input *input, const ta_wasm_content *content)
{
    ta_tinyscript_module *module = content->module;
    ta_arena *arena = content->arena;
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    static const uint8_t metadata_header[] = {'T', 'S', 'M', 0, 1, 0, 0, 0};
    if (!ta_equal(ta_slice(input, sizeof header),
        (ta_bytes){content->metadata ? metadata_header : header, sizeof header})) return false;
    uint8_t last_section = 0;
    bool code = false;
    while (input->position < input->bytes.length) {
        uint8_t kind = ta_byte(input);
        uint32_t length = ta_unsigned(input);
        ta_input section = {ta_slice(input, length), 0, false};
        if (input->failed) return false;
        module->decoding_need = ((size_t)length + 1) * sizeof(ta_instruction);
        if (kind == 0) {
            if (!ta_custom_section(&section, module)) return false;
            continue;
        }
        /* The standard places exception tags between the memory and global sections. */
        unsigned order = kind == 14 && content->metadata ? 11u : kind == 13 ? 6u : kind >= 6 ? (unsigned)kind + 1 : kind;
        if (order <= last_section) return false;
        last_section = (uint8_t)order;
        switch (kind) {
            case 1: if (!ta_decode_types(&section, module, arena)) return false; break;
            case 2: if (!ta_decode_imports(&section, module, arena)) return false; break;
            case 3: if (!ta_decode_functions(&section, module, arena)) return false; break;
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
                const ta_type **tags = ta_allocate(arena, count * sizeof *tags, _Alignof(const ta_type *));
                if (count && !tags) return false;
                module->tags = tags;
                for (uint32_t i = 0; i < count; ++i) {
                    if (ta_byte(&section) != 0) return false;
                    uint32_t type = ta_unsigned(&section);
                    if (type >= module->type_count || module->types[type].result != TA_VOID ||
                        module->types[type].results != NULL) return false;
                    tags[i] = &module->types[type];
                }
                break;
            }
            case 6: if (!ta_decode_globals(&section, module, arena)) return false; break;
            case 7: if (!ta_decode_exports(&section, module, arena)) return false; break;
            case 8: {
                uint32_t start = ta_unsigned(&section);
                if (start < module->import_count || start >= module->function_count) return false;
                const ta_type *type = module->functions[start].type;
                if (type->count || type->result != TA_VOID || type->results != NULL) return false;
                module->start_function = start + 1;
                break;
            }
            case 9: if (!ta_decode_elements(&section, module)) return false; break;
            case 10: case 14:
                if ((kind == 14) != content->metadata || !ta_decode_code(&section, content)) return false;
                code = true;
                break;
            case 11: if (!ta_decode_data(&section, module, arena)) return false; break;
            default: return false;
        }
        if (section.failed || section.position != section.bytes.length) return false;
    }
    if (module->engine_image) {
        uint64_t pages = module->input_memory ? 2u : (module->data.length + (uint64_t)TA_PAGE_BYTES - 1u) / TA_PAGE_BYTES;
        if (!module->memory_declared || module->tag_count != 1 || module->exception_tag != 1 ||
            (module->dispatch_bypass && !module->dispatch) || pages > module->maximum_pages) return false;
        module->pages = (uint32_t)pages;
        if (!ta_engine_references(input->bytes, module)) return false;
    }
    if (!ta_wasm_private_results(module)) return false;
    return (code || module->function_count == module->import_count) && !input->failed &&
        (!content->metadata || module->engine_image);
}

enum { TA_WASM_SECTION_COUNT = 15 };

typedef struct {
    ta_bytes sections[TA_WASM_SECTION_COUNT];
    ta_bytes metadata, relocations;
} ta_wasm_container;

/* Section views only: neither scan copies a module or allocates body storage. */
static bool ta_wasm_container_read(ta_bytes bytes, ta_wasm_container *container)
{
    ta_input input = {bytes, 8, false};
    unsigned previous = 0;
    if (bytes.length < 8) return false;
    while (!input.failed && input.position < bytes.length) {
        uint8_t kind = ta_byte(&input);
        uint32_t length = ta_unsigned(&input);
        ta_bytes bytes_section = ta_slice(&input, length);
        if (input.failed || kind >= TA_WASM_SECTION_COUNT) return false;
        if (!kind) {
            ta_input custom = {bytes_section, 0, false};
            ta_bytes name = ta_read_name(&custom);
            ta_bytes *payload = NULL;
            if (ta_equal(name, ta_text("tinyscript.metadata"))) payload = &container->metadata;
            if (ta_equal(name, ta_text("tinyscript.relocations"))) payload = &container->relocations;
            if (custom.failed || (payload && payload->data)) return false;
            if (payload) *payload = ta_slice(&custom, custom.bytes.length - custom.position);
        } else {
            unsigned order = kind == 13 ? 12u : kind == 12 ? 21u : kind == 14 ? 22u :
                kind >= 6 ? 2u * ((unsigned)kind + 1u) : 2u * kind;
            if (order <= previous || container->sections[kind].data) return false;
            previous = order;
            container->sections[kind] = bytes_section;
        }
    }
    return !input.failed;
}

static uint32_t ta_wasm_section_count(ta_bytes bytes)
{
    if (!bytes.data) return 0;
    ta_input input = {bytes, 0, false};
    uint32_t count = ta_unsigned(&input);
    return input.failed ? UINT32_MAX : count;
}

static bool ta_wasm_read_relocations(ta_bytes bytes, ta_wasm_relocations *facts)
{
    ta_input input = {bytes, 0, false};
    if (ta_unsigned(&input) != 1) return false;
    facts->kept = ta_unsigned(&input);
    facts->imports = ta_unsigned(&input);
    facts->types = ta_unsigned(&input);
    facts->globals = ta_unsigned(&input);
    facts->tables = ta_unsigned(&input);
    facts->elements = ta_unsigned(&input);
    facts->function_count = ta_unsigned(&input);
    if (input.failed || facts->function_count > input.bytes.length - input.position) return false;
    size_t start = input.position;
    for (uint32_t i = 0; i < facts->function_count; ++i) (void)ta_unsigned(&input);
    facts->functions = (ta_bytes){bytes.data + start, input.position - start};
    facts->tag_count = ta_unsigned(&input);
    if (input.failed || facts->tag_count > input.bytes.length - input.position) return false;
    start = input.position;
    for (uint32_t i = 0; i < facts->tag_count; ++i) (void)ta_unsigned(&input);
    facts->tags = (ta_bytes){bytes.data + start, input.position - start};
    return !input.failed && input.position == bytes.length && facts->kept <= UINT32_MAX - facts->imports;
}

/* The merger permits no runtime table, global or tag imports. Count the actual
 * runtime function imports rather than trusting the relocation header. */
static bool ta_wasm_outer_imports(ta_bytes bytes, uint32_t expected)
{
    if (!bytes.data) return expected == 0;
    ta_input input = {bytes, 0, false};
    uint32_t count = ta_unsigned(&input), functions = 0;
    if (count > bytes.length) return false;
    for (uint32_t i = 0; i < count && !input.failed; ++i) {
        (void)ta_read_name(&input);
        (void)ta_read_name(&input);
        uint8_t kind = ta_byte(&input);
        if (kind == 0) {
            ++functions;
            (void)ta_unsigned(&input);
        } else if (kind == 2) {
            uint32_t flags = ta_unsigned(&input);
            uint32_t minimum = ta_unsigned(&input);
            if (flags > 1 || minimum > 65536 || (flags && ta_unsigned(&input) < minimum)) return false;
        } else return false;
    }
    return !input.failed && input.position == bytes.length && functions == expected;
}

static bool ta_wasm_type_equal(const ta_type *left, const ta_type *right)
{
    if (left->count != right->count ||
        !ta_equal((ta_bytes){left->arguments, left->count}, (ta_bytes){right->arguments, right->count})) return false;
    uint32_t results = ta_type_result_count(left);
    if (results != ta_type_result_count(right)) return false;
    for (uint32_t index = 0; index < results; ++index)
        if (ta_type_result_at(left, index) != ta_type_result_at(right, index)) return false;
    return true;
}

static bool ta_wasm_outer_types(ta_bytes bytes, const ta_wasm_content *content)
{
    ta_input input = {bytes, 0, false};
    uint32_t count = ta_unsigned(&input);
    if (input.failed || count > bytes.length / 3) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (ta_byte(&input) != 0x60) return false;
        uint32_t parameters = ta_unsigned(&input);
        ta_bytes arguments = ta_slice(&input, parameters);
        uint32_t results = ta_unsigned(&input);
        ta_bytes result = ta_slice(&input, results);
        if (input.failed) return false;
        if (i >= content->relocations->types) {
            const ta_type *type = &content->module->types[i - content->relocations->types];
            uint32_t expected = ta_type_result_count(type);
            if (parameters != type->count || results != expected ||
                !ta_equal(arguments, (ta_bytes){type->arguments, type->count})) return false;
            for (uint32_t index = 0; index < results; ++index)
                if (result.data[index] != ta_type_result_at(type, index)) return false;
        }
    }
    return input.position == input.bytes.length;
}

static bool ta_wasm_check_aliases(ta_wasm_relocations *facts, const ta_wasm_content *content)
{
    const ta_tinyscript_module *module = content->module;
    size_t bytes = (size_t)facts->function_count * sizeof *facts->inverse;
    content->module->decoding_need = bytes;
    facts->inverse = ta_allocate(content->arena, bytes, _Alignof(ta_wasm_inverse));
    if (bytes && !facts->inverse) return false;
    ta_input functions = {facts->functions, 0, false};
    uint32_t base = facts->imports + facts->kept;
    for (uint32_t i = 0; i < facts->function_count; ++i) {
        uint32_t index = ta_unsigned(&functions);
        if (index >= base) return false;
        uint32_t slot = 0;
        while (slot < facts->inverse_count && facts->inverse[slot].merged < index) ++slot;
        if (slot < facts->inverse_count && facts->inverse[slot].merged == index) {
            uint32_t previous = facts->inverse[slot].original;
            if (module->imports[i] != module->imports[previous] ||
                !ta_wasm_type_equal(module->functions[i].type, module->functions[previous].type)) return false;
            continue;
        }
        for (uint32_t j = facts->inverse_count; j > slot; --j) facts->inverse[j] = facts->inverse[j - 1];
        facts->inverse[slot] = (ta_wasm_inverse){index, i};
        ++facts->inverse_count;
    }
    ta_input tags = {facts->tags, 0, false};
    for (uint32_t i = 0; i < facts->tag_count; ++i) {
        uint32_t index = ta_unsigned(&tags);
        ta_input previous = {facts->tags, 0, false};
        for (uint32_t j = 0; j < i; ++j)
            if (ta_unsigned(&previous) == index && !ta_wasm_type_equal(module->tags[i], module->tags[j])) return false;
    }
    return !functions.failed && !tags.failed;
}

static bool ta_wasm_check_outer(const ta_wasm_container *outer, const ta_wasm_container *guest,
    const ta_wasm_content *content)
{
    const ta_tinyscript_module *module = content->module;
    const ta_wasm_relocations *facts = content->relocations;
    uint32_t defined = module->function_count - module->import_count;
    if (facts->function_count != module->import_count || facts->tag_count != module->tag_count ||
        !ta_wasm_outer_imports(outer->sections[2], facts->imports) ||
        (uint64_t)facts->kept + defined != ta_wasm_section_count(outer->sections[3]) ||
        (uint64_t)facts->kept + defined != ta_wasm_section_count(outer->sections[10]) ||
        (uint64_t)facts->types + module->type_count != ta_wasm_section_count(outer->sections[1]) ||
        (uint64_t)facts->globals + module->global_count != ta_wasm_section_count(outer->sections[6]) ||
        (uint64_t)facts->tables + module->table_count != ta_wasm_section_count(outer->sections[4]) ||
        (uint64_t)facts->elements + ta_wasm_section_count(guest->sections[9]) != ta_wasm_section_count(outer->sections[9]) ||
        (uint64_t)facts->imports + facts->kept + defined > UINT32_MAX ||
        !ta_wasm_outer_types(outer->sections[1], content)) return false;
    uint32_t tags = ta_wasm_section_count(outer->sections[13]);
    ta_input tag_map = {facts->tags, 0, false};
    for (uint32_t i = 0; i < facts->tag_count; ++i)
        if (ta_unsigned(&tag_map) >= tags) return false;
    ta_input declarations = {outer->sections[3], 0, false};
    (void)ta_unsigned(&declarations);
    if (facts->kept > declarations.bytes.length - declarations.position) return false;
    for (uint32_t i = 0; i < facts->kept; ++i) (void)ta_unsigned(&declarations);
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        uint32_t type = ta_unsigned(&declarations);
        if (!ta_inverse_offset(&type, facts->types, module->type_count) ||
            module->functions[i].type != &module->types[type]) return false;
    }
    return !declarations.failed && declarations.position == declarations.bytes.length;
}

static bool ta_wasm_outer_bodies(const ta_wasm_container *outer, const ta_wasm_container *guest,
    const ta_wasm_content *content)
{
    ta_tinyscript_module *module = content->module;
    ta_arena *arena = content->arena;
    uint32_t count = module->function_count - module->import_count;
    module->bodies = ta_allocate(arena, ((size_t)count + 1) * sizeof *module->bodies, _Alignof(ta_bytes));
    if (!module->bodies) return false;
    ta_input code = {outer->sections[10], 0, false};
    ta_input locals = {guest->sections[14], 0, false};
    (void)ta_unsigned(&code);
    if (ta_unsigned(&locals) != count) return false;
    for (uint32_t i = 0; i < content->relocations->kept; ++i) {
        uint32_t length = ta_unsigned(&code);
        (void)ta_slice(&code, length);
        if (code.failed) return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t length = ta_unsigned(&code);
        ta_input body = {ta_slice(&code, length), 0, false};
        uint32_t local_length = ta_unsigned(&locals);
        ta_bytes declaration = ta_slice(&locals, local_length);
        if (code.failed || locals.failed || !ta_equal(ta_slice(&body, declaration.length), declaration) || body.failed)
            return false;
        ta_preparing_bodies(module)[i] = (ta_bytes){body.bytes.data + body.position, body.bytes.length - body.position};
    }
    return !code.failed && !locals.failed && code.position == code.bytes.length && locals.position == locals.bytes.length;
}

bool ta_decode_wasm(const ta_wasm_decode *call)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    static const uint8_t metadata_header[] = {'T', 'S', 'M', 0, 1, 0, 0, 0};
    ta_wasm_content content = {.module = call->module, .arena = call->arena, .inspection = call->inspection};
    ta_bytes bytes = call->input->bytes;
    if (bytes.length < 8) return false;
    content.metadata = ta_equal((ta_bytes){bytes.data, 8}, (ta_bytes){metadata_header, sizeof metadata_header});
    if (content.metadata) {
        if (call->inspection || !ta_decode_wasm_sections(call->input, &content)) return false;
    } else {
        if (!ta_equal((ta_bytes){bytes.data, 8}, (ta_bytes){header, sizeof header})) return false;
        ta_wasm_container outer = {0};
        if (!ta_wasm_container_read(bytes, &outer)) return false;
        if (outer.metadata.data || outer.relocations.data) {
            ta_wasm_relocations facts = {0};
            ta_wasm_container guest = {0};
            if (!outer.metadata.data || !outer.relocations.data || outer.sections[14].data ||
                !ta_wasm_read_relocations(outer.relocations, &facts) ||
                !ta_wasm_container_read(outer.metadata, &guest) || guest.metadata.data || guest.relocations.data) return false;
            content.metadata = true;
            content.relocations = &facts;
            ta_input metadata = {outer.metadata, 0, false};
            if (!ta_decode_wasm_sections(&metadata, &content) || facts.function_count != call->module->import_count ||
                facts.tag_count != call->module->tag_count) return false;
            size_t inverse_mark = call->arena->used;
            if (!ta_wasm_check_aliases(&facts, &content) || !ta_wasm_check_outer(&outer, &guest, &content)) return false;
            if (!call->inspection) call->arena->used = inverse_mark;
            if (call->inspection && (!ta_wasm_outer_bodies(&outer, &guest, &content) || !ta_decode_bodies(&content))) return false;
            call->input->position = bytes.length;
        } else {
            if (!ta_decode_wasm_sections(call->input, &content) ||
                (call->module->bodies && (!call->module->engine_image || call->inspection) && !ta_decode_bodies(&content)))
                return false;
        }
    }
    return ta_finish_abi(call->module) && ta_bind_source_text(call->module, call->arena) &&
        ta_prepare_layouts(call->module, call->arena);
}
