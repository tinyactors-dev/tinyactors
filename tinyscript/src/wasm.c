#include "runtime.h"
#include "regexp.h"

typedef struct {
    uint32_t instruction;
    uint32_t alternative;
    uint32_t base;
    uint8_t result;
    bool unreachable;
} ta_control;

typedef struct {
    const ta_tinyscript_module *module;
    ta_prepared_function *function;
    ta_instruction *instructions;
    uint8_t *jump_top; /* Temporary destinations grow down in the reserved instruction space. */
    uint8_t values[TA_VALUE_DEPTH];
    ta_control control[TA_CONTROL_DEPTH];
    uint32_t value_count;
    uint32_t control_count;
    uint32_t count;
    bool writes_memory; /* The body stores to linear memory. */
} ta_validation;

uint8_t ta_byte(ta_input *input)
{
    if (input->position >= input->bytes.length) {
        input->failed = true;
        return 0;
    }
    return input->bytes.data[input->position++];
}

uint32_t ta_unsigned(ta_input *input)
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

ta_bytes ta_slice(ta_input *input, size_t count)
{
    if (input->failed || count > input->bytes.length - input->position) {
        input->failed = true;
        return (ta_bytes){0};
    }
    ta_bytes result = {input->bytes.data + input->position, count};
    input->position += count;
    return result;
}

ta_bytes ta_read_name(ta_input *input)
{
    uint32_t length = ta_unsigned(input);
    ta_bytes name = ta_slice(input, length);
    if (!ta_valid_utf8(name)) input->failed = true;
    return name;
}

bool ta_find_position(ta_bytes records, ta_throw_position *position)
{
    ta_input input = {records, 0, false};
    uint32_t name_count = ta_unsigned(&input);
    if (name_count > records.length) return false;
    size_t names = input.position;
    for (uint32_t name = 0; name < name_count && !input.failed; ++name) ta_read_name(&input);
    uint32_t count = ta_unsigned(&input), function = 0, instruction = 0, found = UINT32_MAX;
    position->file = (ta_bytes){0};
    position->line = position->column = 0;
    for (uint32_t entry = 0; entry < count && !input.failed; ++entry) {
        uint32_t step = ta_unsigned(&input), ordinal = ta_unsigned(&input), source = ta_unsigned(&input);
        uint32_t line = ta_unsigned(&input), column = ta_unsigned(&input);
        if (source >= name_count || line == 0 || column == 0 || step > UINT32_MAX - function) return false;
        if (entry == 0 || step != 0) instruction = ordinal;
        else if (ordinal == 0 || ordinal > UINT32_MAX - instruction) return false;
        else instruction += ordinal;
        function += step;
        if (function != position->function || instruction > position->instruction) continue;
        found = source;
        position->line = line;
        position->column = column;
    }
    if (input.failed || input.position != records.length) return false;
    input.position = names;
    if (found != UINT32_MAX)
        for (uint32_t name = 0; name <= found; ++name) position->file = ta_read_name(&input);
    return true;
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
        if (count > 1) return false;
        type->result = count ? ta_byte(input) : TA_VOID;
        if (count && !ta_value_type(type->result)) return false;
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
    module->import_count = ta_unsigned(input);
    if (module->import_count > TA_ALL_INTRINSICS + TA_LITERAL_FIELDS ||
        !ta_reserve_functions(module, module->import_count, arena)) return false;
    uint32_t hint = 0;
    for (uint32_t index = 0; index < module->import_count; ++index) {
        if (!ta_equal(ta_read_name(input), ta_text("tinyscript"))) return false;
        ta_bytes name = ta_read_name(input);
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
        if (intrinsic == TA_ALL_INTRINSICS || ta_byte(input) != 0) return false;
        module->imports[index] = (uint16_t)intrinsic;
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
        if (type >= module->type_count || module->types[type].count > TA_MAX_PARAMETERS) return false;
        ta_preparing_functions(module)[index].type = &module->types[type];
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
        if (kind != 0 || (module->memory_exported && ta_equal(name, ta_text("memory"))))
            return false;
        if (index < module->import_count || index >= module->function_count ||
            module->functions[index].name.length != 0) return false;
        ta_preparing_functions(module)[index].name = name;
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
        case TA_OP_CALL:
            if (argument >= state->module->function_count) return false;
            return ta_validate_call(state, state->module->functions[argument].type);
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
    ta_instruction instruction = {.opcode = opcode, .target = TA_NO_TARGET};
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

static uint32_t ta_label_destination(const ta_validation *state, uint32_t opening)
{
    if (opening == TA_NO_TARGET) return state->count - 1;
    const ta_instruction *label = &state->instructions[opening];
    return label->opcode == TA_OP_LOOP ? opening + 1 : label->block_end;
}

/* A function body's locals: their types, exactly as many as it declares; the runs are read once to
 * count them. */
static bool ta_decode_locals(ta_input *input, ta_prepared_function *function, ta_arena *arena)
{
    size_t start = input->position;
    uint32_t runs = ta_unsigned(input), total = function->type->count;
    if (runs > TA_MAX_LOCALS) return false;
    for (uint32_t run = 0; run < runs; ++run) {
        uint32_t count = ta_unsigned(input);
        if (!ta_value_type(ta_byte(input)) || count > TA_MAX_LOCALS - total) return false;
        total += count;
    }
    uint8_t *types = input->failed ? NULL : ta_allocate(arena, total ? total : 1, 1);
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

static bool ta_decode_code(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t count = ta_unsigned(input);
    if (module->function_count < module->import_count || count != module->function_count - module->import_count)
        return false;
    module->bodies = ta_allocate(arena, (count ? count : 1) * sizeof *module->bodies, _Alignof(ta_bytes));
    if (module->bodies == NULL) return false;
    /* The locals now; the instructions once tinyscript.bc says which functions run without them
     * (ta_decode_bodies). */
    for (uint32_t index = module->import_count; index < module->function_count; ++index) {
        uint32_t length = ta_unsigned(input);
        ta_input body = {ta_slice(input, length), 0, false};
        module->decoding_need = (size_t)length + TA_MAX_LOCALS; /* A run's count can name thousands in a few bytes. */
        if (input->failed || !ta_decode_locals(&body, &ta_preparing_functions(module)[index], arena)) return false;
        ta_preparing_bodies(module)[index - module->import_count] = (ta_bytes){body.bytes.data + body.position, length - body.position};
    }
    return true;
}

/* A function's instructions, decoded and validated on first need; nothing for one already decoded. */
static bool ta_decode_pending(ta_tinyscript_module *module, uint32_t index, ta_arena *arena)
{
    ta_bytes *pending = &ta_preparing_bodies(module)[index - module->import_count];
    if (pending->data == NULL) return true;
    ta_input body = {*pending, 0, false};
    ta_validation state = {.module = module, .function = &ta_preparing_functions(module)[index]};
    module->decoding_need = (pending->length + 1) * sizeof(ta_instruction);
    if (!ta_decode_body(&body, &state, arena)) return false;
    module->memory_writable |= state.writes_memory;
    *pending = (ta_bytes){0};
    return true;
}

/* Marks in listed the functions tinyscript.bc carries register code for. A malformed section marks
 * what it reached: its loader refuses it later. */
static void ta_bc_listed(const ta_tinyscript_module *module, uint8_t *listed)
{
    ta_input input = {module->bc_records, 0, false};
    uint32_t defined_count = module->function_count - module->import_count;
    uint32_t entry_count = ta_unsigned(&input);
    for (uint32_t entry = 0; entry < entry_count && !input.failed; ++entry) {
        uint32_t fields[9]; /* The header ta_load_bc_section reads; the last two, suspended_width and dropped lanes, unused here. */
        for (uint32_t k = 0; k < 9u; ++k) fields[k] = ta_unsigned(&input);
        uint32_t def_index = fields[0], const_count = fields[2], op_count = fields[3], arg_count = fields[4];
        uint32_t handler_count = fields[5], pool_count = fields[6];
        if (input.failed || def_index >= defined_count || handler_count > op_count) return;
        listed[def_index] = 1;
        input.position += ((size_t)const_count + pool_count) * 8u + (size_t)op_count * 8u + (size_t)arg_count;
        if (input.position > input.bytes.length) return;
        for (uint32_t k = 0; k < handler_count * 3u; ++k) ta_unsigned(&input);
        input.position += handler_count * 2u;
        if (input.position > input.bytes.length) return;
    }
}

/* The instructions of every function without register code, and of those prepare.c reads as
 * patterns: the dispatch and each table's slot 1 (ta_plain_dispatch). A function with register code
 * keeps its body undecoded unless its loader declines it (ta_prepare_module). */
static bool ta_decode_bodies(ta_tinyscript_module *module, ta_arena *arena)
{
    uint32_t defined_count = module->function_count - module->import_count;
    if (defined_count == 0) return true;
    uint8_t *listed = ta_allocate(arena, defined_count, 1);
    if (listed == NULL) return false;
    ta_zero(listed, defined_count);
    if (module->bc_records.length) ta_bc_listed(module, listed);
    if (module->dispatch > module->import_count && module->dispatch <= module->function_count)
        listed[module->dispatch - 1 - module->import_count] = 0;
    for (uint32_t t = 0; t < module->table_count; ++t) {
        uint32_t entry = module->tables[t].length > 1 ? module->tables[t].slots[1] : 0;
        if (entry > module->import_count && entry <= module->function_count) listed[entry - 1 - module->import_count] = 0;
    }
    for (uint32_t def = 0; def < defined_count; ++def)
        if (!listed[def] && !ta_decode_pending(module, module->import_count + def, arena)) return false;
    return true;
}

static bool ta_custom_section(ta_input *section, ta_tinyscript_module *module)
{
    ta_bytes name = ta_read_name(section);
    if (section->failed) return false;
    if (ta_equal(name, ta_text("tinyscript.promise"))) {
        /* Legacy custom section from images predating native Promise drivers: validate shape and ignore. */
        uint8_t version = ta_byte(section);
        if (version != 1 && version != 2) return false;
        if (ta_unsigned(section) == UINT32_MAX) return false;
        if (version == 2 && ta_unsigned(section) == UINT32_MAX) return false;
        return !section->failed && section->position == section->bytes.length;
    }
    if (ta_equal(name, ta_text("tinyscript.modules"))) {
        if (module->module_texts.data || ta_byte(section) != 1) return false;
        module->module_texts = ta_slice(section, section->bytes.length - section->position);
        return !section->failed;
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
        module->callable_version = ta_byte(section);
        if (module->callable_records.data || module->callable_version < 1 || module->callable_version > 2) return false;
        module->callable_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->callable_records.length != 0;
    }
    if (ta_equal(name, ta_text("tinyscript.regexp"))) {
        if (module->regexp_records.data || ta_byte(section) != 1) return false;
        module->regexp_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed;
    }
    if (ta_equal(name, ta_text("tinyscript.intrinsics"))) {
        /* The families its program can reach, as bits (d-intrinsic-families); an image without the
         * section builds every family. Each version knows the bits TA_FAMILIES_KNOWN gives it (1: typed
         * and proxy, 2: and the collections, 3: and Date, 4: and web, 5: and URL), so an older image builds the families it
         * could not name; a bit its version does not know refuses the image. */
        uint8_t version = ta_byte(section);
        if (module->families_known || version < 1 || version > TA_FAMILIES_VERSION) return false;
        uint32_t families = ta_unsigned(section);
        if (families & ~(uint32_t)TA_FAMILIES_KNOWN[version]) return false;
        families |= TA_FAMILY_ALL & ~(uint32_t)TA_FAMILIES_KNOWN[version];
        if (section->failed || families & ~(uint32_t)TA_FAMILY_ALL || section->position != section->bytes.length) return false;
        module->families_known = true;
        module->unbuilt_families = (uint8_t)(TA_FAMILY_ALL & ~families);
        return true;
    }
    if (ta_equal(name, ta_text("tinyscript.positions"))) {
        if (module->position_records.data || ta_byte(section) != 1) return false;
        module->position_records = ta_slice(section, section->bytes.length - section->position);
        ta_throw_position probe = {.function = UINT32_MAX};
        return !section->failed && ta_find_position(module->position_records, &probe);
    }
    if (ta_equal(name, ta_text("tinyscript.bc"))) {
        if (module->bc_records.data || ta_byte(section) != 1) return false;
        module->bc_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->bc_records.length != 0;
    }
    if (ta_equal(name, ta_text("tinyscript.bc-positions"))) {
        if (module->bc_position_records.data || ta_byte(section) != 1) return false;
        module->bc_position_records = ta_slice(section, section->bytes.length - section->position);
        ta_throw_position probe = {.function = UINT32_MAX};
        return !section->failed && ta_find_position(module->bc_position_records, &probe);
    }
    if (ta_equal(name, ta_text("tinyscript.session-variables"))) {
        if (module->session_variable_records.data || ta_byte(section) != 1) return false;
        module->session_variable_records = ta_slice(section, section->bytes.length - section->position);
        ta_input records = {module->session_variable_records, 0, false};
        for (uint32_t count = ta_unsigned(&records); count && !records.failed; --count) {
            ta_bytes variable = ta_slice(&records, ta_unsigned(&records));
            ta_unsigned(&records);
            if (!variable.length || ta_byte(&records) > 1) return false;
        }
        return !section->failed && !records.failed && records.position == records.bytes.length;
    }
    if (ta_equal(name, ta_text("tinyscript.namespace"))) {
        if (module->namespace_records.data || ta_byte(section) != 1) return false;
        module->namespace_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->namespace_records.length != 0;
    }
    /* Every tinyscript.* section is required knowledge (d-image-sections): one this runtime does
     * not know refuses the image, named in the diagnostic. */
    static const char prefix[] = "tinyscript.";
    bool ours = name.length >= sizeof prefix - 1 && ta_equal((ta_bytes){name.data, sizeof prefix - 1}, ta_text(prefix));
    if (ours && !ta_equal(name, ta_text("tinyscript.abi"))) {
        module->refused_section = name;
        return false;
    }
    if (!ours) return true;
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
        ta_preparing_globals(module)[i] = (ta_global){value, writable ? ++module->mutable_globals : 0, type};
    }
    return !input->failed;
}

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
        module->decoding_need = ((size_t)length + 1) * sizeof(ta_instruction);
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
                    if (type >= module->type_count || module->types[type].result != TA_VOID) return false;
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
    return (code || module->function_count == module->import_count) && !input->failed &&
        (!code || ta_decode_bodies(module, arena)) && ta_finish_abi(module) &&
        ta_bind_source_text(module, arena) && ta_prepare_layouts(module, arena);
}

/* Why the image was refused: a section this runtime does not know, named, in the workspace. */
static const char *ta_refusal(const ta_tinyscript_module *module, ta_arena *arena)
{
    static const char generic[] = "invalid or unsupported WebAssembly image";
    static const char unknown[] = "unknown image section ";
    ta_bytes name = module->refused_section;
    if (!name.data) return generic;
    char *message = ta_allocate(arena, sizeof unknown + name.length, 1);
    if (!message) return generic;
    ta_copy(message, unknown, sizeof unknown - 1);
    for (size_t index = 0; index < name.length; ++index)
        message[sizeof unknown - 1 + index] = name.data[index] >= 0x20 && name.data[index] < 0x7f ? (char)name.data[index] : '?';
    message[sizeof unknown - 1 + name.length] = 0;
    return message;
}

/* tinyscript.regexp version 1: a count, then each program with its length. Index the programs and
 * check each once, so a match never reads past its program or the input. */
static bool ta_index_regexps(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->regexp_records.data) return true;
    ta_input input = {module->regexp_records, 0, false};
    uint32_t count = ta_unsigned(&input);
    if (input.failed || count > input.bytes.length) return false;
    uint32_t *offsets = ta_allocate(arena, 2 * (size_t)count * sizeof *offsets, _Alignof(uint32_t));
    if (count && !offsets) return false;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t length = ta_unsigned(&input);
        size_t start = input.position;
        ta_bytes program = ta_slice(&input, length);
        if (input.failed) return false;
        ta_buffer scratch = {arena->data + arena->used, arena->capacity - arena->used, 0};
        if (!ta_regexp_program_check(program, &scratch)) return false;
        offsets[2 * index] = (uint32_t)start;
        offsets[2 * index + 1] = length;
    }
    if (input.position != input.bytes.length) return false;
    module->regexp_offsets = offsets;
    module->regexp_count = count;
    return true;
}

/* UTF-16 code-unit order of two keys' units. */
static int ta_compare_units(ta_bytes left, ta_bytes right)
{
    size_t count = (left.length < right.length ? left.length : right.length) / 2;
    for (size_t i = 0; i < count; ++i) {
        unsigned a = left.data[2 * i] | (unsigned)left.data[2 * i + 1] << 8;
        unsigned b = right.data[2 * i] | (unsigned)right.data[2 * i + 1] << 8;
        if (a != b) return a < b ? -1 : 1;
    }
    return left.length == right.length ? 0 : left.length < right.length ? -1 : 1;
}

/* A namespace export's global holds what its type boxes: an i64 for a dynamic value, an f64 for a
 * number, an i32 for the other tags. */
static bool ta_namespace_type(uint8_t type, uint8_t lane)
{
    if (type == TA_DYNAMIC) return lane == TA_I64;
    if (type == TA_NUMBER) return lane == TA_NUMBER;
    return (type == TA_BOOLEAN || (type >= 1 && type <= TA_NAMESPACE)) && ta_wasm_type(type) == TA_BOOLEAN && lane == TA_BOOLEAN;
}

/* tinyscript.namespace version 1 (d-namespace-object): every descriptor checked before anything
 * runs, so a namespace's [[Get]] reads only globals and slots that exist, of the type it boxes,
 * and finds its keys by a binary search over strictly ascending code units. */
static bool ta_index_namespaces(ta_tinyscript_module *module, ta_arena *arena)
{
    if (!module->namespace_records.data) return true;
    ta_input input = {module->namespace_records, 0, false};
    uint32_t count = ta_unsigned(&input);
    if (input.failed || count > input.bytes.length) return false;
    ta_namespace_descriptor *descriptors = ta_allocate(arena, (size_t)count * sizeof *descriptors + 1, _Alignof(ta_namespace_descriptor));
    if (!descriptors) return false;
    for (uint32_t index = 0; index < count; ++index) {
        uint32_t exports = ta_unsigned(&input);
        if (input.failed || exports > input.bytes.length - input.position) return false;
        ta_namespace_entry *entries = ta_allocate(arena, (size_t)exports * sizeof *entries + 1, _Alignof(ta_namespace_entry));
        if (!entries) return false;
        for (uint32_t i = 0; i < exports; ++i) {
            ta_namespace_entry *entry = &entries[i];
            entry->key = ta_unsigned(&input);
            entry->binding = ta_unsigned(&input);
            entry->flag = ta_unsigned(&input);
            entry->slot = ta_unsigned(&input);
            entry->type = ta_byte(&input);
            if (input.failed || entry->key > INT32_MAX || !ta_literal_utf16_at(module->data, entry->key, &entry->units) ||
                (i && ta_compare_units(entries[i - 1].units, entry->units) >= 0)) return false;
            if (entry->binding) {
                if (entry->slot || entry->binding > module->global_count ||
                    !ta_namespace_type(entry->type, module->globals[entry->binding - 1].type)) return false;
            } else if (entry->flag || !entry->slot || !module->table_count || entry->slot >= module->tables[0].length ||
                       !module->tables[0].slots[entry->slot]) return false;
            if (entry->flag && (entry->flag > module->global_count || module->globals[entry->flag - 1].type != TA_BOOLEAN))
                return false;
        }
        descriptors[index] = (ta_namespace_descriptor){entries, exports};
    }
    if (input.position != input.bytes.length) return false;
    module->namespaces = descriptors;
    module->namespace_count = count;
    return true;
}

typedef struct {
    ta_prepared_function *function;
    const ta_bc_op *ops;
    double *constants;
    double *pool;
    uint32_t root_count;
    uint32_t constant_count;
    uint32_t constant_capacity;
    uint32_t pool_count;
    uint32_t pool_capacity;
    uint32_t op_count;
    uint32_t arg_count;
    uint32_t dispatch_arity;
    bool usable;
} ta_bc_load_state;

static uint16_t ta_read_u16_le(ta_input *input)
{
    uint16_t low = ta_byte(input);
    uint16_t high = ta_byte(input);
    return (uint16_t)(low | (uint16_t)(high << 8));
}

static uint64_t ta_read_u64_le(ta_input *input)
{
    uint64_t value = 0;
    for (uint32_t shift = 0; shift < 64u; shift += 8u)
        value |= (uint64_t)ta_byte(input) << shift;
    return value;
}

/* The operands a WebAssembly scalar operator takes, as TA_BC_SCALAR runs it: 1 for a load or a
 * unary operator, 2 for a binary one, 0 for anything else. */
static uint32_t ta_bc_scalar_arity(uint8_t opcode)
{
    if (opcode >= TA_OP_I32_LOAD && opcode <= TA_OP_I64_LOAD32_U) return 1;
    if (opcode < TA_OP_I32_EQZ || opcode > TA_OP_I64_EXTEND32_S) return 0;
    if (opcode == TA_OP_I32_EQZ || opcode == TA_OP_I64_EQZ || (opcode >= TA_OP_I32_CLZ && opcode <= TA_OP_I32_POPCNT) ||
        (opcode >= TA_OP_I64_CLZ && opcode <= TA_OP_I64_POPCNT) || (opcode >= TA_OP_F32_ABS && opcode <= TA_OP_F32_SQRT) ||
        (opcode >= TA_OP_F64_ABS && opcode <= TA_OP_F64_SQRT) || opcode >= TA_OP_I32_WRAP_I64) return 1;
    return 2;
}

/* A call's operand list: count registers at its offset, inside the function's list. */
static bool ta_bc_valid_args(const ta_bc_load_state *state, const ta_bc_op *op, uint32_t count)
{
    return ta_bc_args_offset(op) + count <= state->arg_count;
}

/* A jump's or a catch's target: an instruction of the function that runs, not a far jump's target. */
static bool ta_bc_valid_target(const ta_bc_load_state *state, uint32_t target)
{
    return target < state->op_count && state->ops[target].opcode != TA_BC_FAR_TARGET;
}

/* The jump a far target at at belongs to, past the run of targets before it: a far jump right
 * before it, or a table whose targets reach it. UINT32_MAX for none. */
static uint32_t ta_bc_target_owner(const ta_bc_op *ops, uint32_t at)
{
    uint32_t head = at;
    while (head > 0 && ops[head].opcode == TA_BC_FAR_TARGET) --head;
    uint8_t opcode = ops[head].opcode;
    if (opcode == TA_BC_JMP_TABLE && at - head <= ops[head].aux) return head;
    if (opcode >= TA_BC_JMP_FAR && opcode <= TA_BC_JMP_I32_CMP_FAR && at - head == 1u) return head;
    return UINT32_MAX;
}

static bool ta_bc_validate_op(const ta_tinyscript_module *module, ta_bc_load_state *state, ta_bc_op *op)
{
    uint32_t width = state->root_count + state->constant_count;
    if (op->cost == 0 || op->opcode >= TA_BC_OPCODE_COUNT) return false;
    switch (op->opcode) {
        case TA_BC_NOP:
            return true;
        case TA_BC_MOV:
            return op->dst < width && op->a < width && (op->c == 0 || op->b < width);
        case TA_BC_GLOBAL_GET: {
            if (op->dst >= width || op->aux >= module->global_count) return false;
            uint32_t slot = module->globals[op->aux].slot;
            if (slot == 0) { /* An immutable global: its value a constant, in a register or the pool. */
                double value = module->globals[op->aux].initial.number;
                if (state->constant_count < state->constant_capacity && width < 255u) {
                    uint32_t index = state->constant_count++;
                    state->constants[index] = value;
                    op->opcode = TA_BC_MOV;
                    op->a = (uint8_t)(state->root_count + index);
                    op->aux = 0;
                    return true;
                }
                if (state->pool_count >= state->pool_capacity) {
                    state->usable = false;
                    return true;
                }
                state->pool[state->pool_count] = value;
                op->opcode = TA_BC_CONST;
                uint32_t index = state->pool_count++;
                op->aux = (uint16_t)index;
                op->b = (uint8_t)(index >> 16);
                op->c = (uint8_t)(index >> 24);
                return true;
            }
            if (slot > UINT16_MAX) { state->usable = false; return true; }
            op->aux = (uint16_t)slot;
            return true;
        }
        case TA_BC_GLOBAL_SET: {
            if (op->a >= width || op->aux >= module->global_count) return false;
            uint32_t slot = module->globals[op->aux].slot;
            if (slot == 0 || slot > UINT16_MAX) return false;
            op->aux = (uint16_t)slot;
            return true;
        }
        case TA_BC_GLOBAL_INIT_GET: {
            if (op->dst >= width || op->a >= module->global_count || op->aux >= module->global_count) return false;
            uint32_t flag_slot = module->globals[op->a].slot;
            uint32_t value_slot = module->globals[op->aux].slot;
            if (flag_slot == 0 || flag_slot > UINT16_MAX || value_slot == 0 || value_slot > UINT16_MAX) {
                state->usable = false;
                return true;
            }
            /* The flag's slot in b (low byte) and c (high byte): a realm has more than 255. */
            op->b = (uint8_t)(flag_slot & 0xffu);
            op->c = (uint8_t)(flag_slot >> 8);
            op->aux = (uint16_t)value_slot;
            return true;
        }
        case TA_BC_CONST:
            return op->dst < width && ta_bc_wide_operand(op) < state->pool_count;
        case TA_BC_WIDE_GET:
            return op->dst < width && op->aux >= 255u && op->aux < state->root_count;
        case TA_BC_WIDE_SET:
            return op->a < width && op->aux >= 255u && op->aux < state->root_count;
        case TA_BC_PACK_WORD:
        case TA_BC_F64_ADD: case TA_BC_F64_SUB: case TA_BC_F64_MUL: case TA_BC_F64_DIV:
        case TA_BC_I64_EQ: case TA_BC_I64_NE: case TA_BC_I64_OR:
        case TA_BC_F64_CMP: case TA_BC_I32_ARITH: case TA_BC_I32_CMP:
            return op->dst < width && op->a < width && op->b < width;
        case TA_BC_F64_NEG: case TA_BC_I32_EQZ: case TA_BC_I64_EXTEND_I32_U:
        case TA_BC_I32_WRAP_I64: case TA_BC_F64_CONVERT_I32_S:
            return op->dst < width && op->a < width;
        case TA_BC_JMP:
            return ta_bc_valid_target(state, op->aux) && (op->c == 0 || (op->dst < width && op->a < width));
        case TA_BC_JMP_FALSE: case TA_BC_JMP_TRUE:
            return ta_bc_valid_target(state, op->aux) && op->a < width;
        case TA_BC_JMP_I64_CMP: case TA_BC_JMP_F64_CMP: case TA_BC_JMP_I32_CMP:
            return ta_bc_valid_target(state, op->aux) && op->a < width && op->b < width;
        case TA_BC_JMP_FAR: case TA_BC_JMP_FALSE_FAR: case TA_BC_JMP_TRUE_FAR:
        case TA_BC_JMP_I64_CMP_FAR: case TA_BC_JMP_F64_CMP_FAR: case TA_BC_JMP_I32_CMP_FAR: {
            uint32_t at = (uint32_t)(op - state->ops);
            if (at + 1u >= state->op_count || op[1].opcode != TA_BC_FAR_TARGET || !ta_bc_valid_target(state, ta_bc_wide_operand(op + 1)))
                return false;
            if (op->opcode == TA_BC_JMP_FAR) return op->c == 0 || (op->dst < width && op->a < width);
            if (op->opcode == TA_BC_JMP_FALSE_FAR || op->opcode == TA_BC_JMP_TRUE_FAR) return op->a < width;
            return op->a < width && op->b < width;
        }
        case TA_BC_JMP_TABLE: {
            uint32_t at = (uint32_t)(op - state->ops);
            if (op->aux == 0 || at + op->aux >= state->op_count || op->a >= width) return false;
            for (uint32_t k = 1; k <= op->aux; ++k)
                if (op[k].opcode != TA_BC_FAR_TARGET || !ta_bc_valid_target(state, ta_bc_wide_operand(op + k))) return false;
            return true;
        }
        case TA_BC_FAR_TARGET:
            return ta_bc_target_owner(state->ops, (uint32_t)(op - state->ops)) != UINT32_MAX;
        case TA_BC_RETURN: {
            bool has_result = state->function->type->result != TA_VOID;
            if ((op->a != 0) != has_result) return false;
            return !has_result || op->dst < width;
        }
        case TA_BC_SHAPE_WRITE:
        case TA_BC_SHAPE_LITERAL:
            if (op->dst >= width || op->aux >= module->import_count) return false;
            return ta_bc_valid_args(state, op, op->a) && op->a == module->functions[op->aux].type->count;
        case TA_BC_DISPATCH_CALL: {
            /* The dispatch, or the native frame import in its place, of the generic call's signature. */
            if (op->dst >= width || op->aux >= module->function_count) return false;
            const ta_type *type = module->functions[op->aux].type;
            if (op->aux < module->import_count && (op->aux >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS ||
                module->imports[op->aux] != TA_INTRINSIC_CALL_NATIVE_FRAME)) return false;
            if (op->aux >= module->import_count && op->aux + 1u != module->dispatch) return false;
            return type->count >= 3u && op->a <= type->count - 3u && type->result != TA_VOID &&
                   ta_bc_valid_args(state, op, (uint32_t)op->a + 2u);
        }
        case TA_BC_SCALAR: {
            uint32_t arity = ta_bc_scalar_arity(op->c);
            return arity != 0 && op->aux == arity && op->dst < width && op->a < width && (arity < 2u || op->b < width);
        }
        case TA_BC_CALL_INDIRECT: {
            if (module->table_count == 0 || op->aux >= module->type_count) return false;
            const ta_type *type = &module->types[op->aux];
            uint32_t argc = op->c & 0x7fu;
            bool has_result = (op->c & 0x80u) != 0;
            if (argc != type->count + 1u || has_result != (type->result != TA_VOID)) return false;
            if (has_result && op->dst >= width) return false;
            if (argc > 2u) return ta_bc_valid_args(state, op, argc);
            return op->a < width && (argc < 2u || op->b < width);
        }
        case TA_BC_CALL_GUEST: {
            if (op->aux < module->import_count || op->aux >= module->function_count) return false;
            const ta_type *type = module->functions[op->aux].type;
            uint32_t argc = op->c & 0x7fu;
            bool has_result = (op->c & 0x80u) != 0;
            if (argc != type->count || has_result != (type->result != TA_VOID)) return false;
            if (has_result && op->dst >= width) return false;
            if (argc > 2u) return ta_bc_valid_args(state, op, argc);
            return (argc < 1u || op->a < width) && (argc < 2u || op->b < width);
        }
        case TA_BC_THROW:
            if (op->aux >= module->tag_count) return false;
            if ((op->b != 0) != (module->tags[op->aux]->count == 1u)) return false;
            return op->b == 0 || op->a < width;
        case TA_BC_TRAP:
            return true;
        case TA_BC_CALL_INTRINSIC: {
            if (op->aux >= module->import_count) return false;
            const ta_type *type = module->functions[op->aux].type;
            uint32_t argc = op->c & 0x7fu;
            bool has_result = (op->c & 0x80u) != 0;
            if (argc != type->count || has_result != (type->result != TA_VOID)) return false;
            if (has_result && op->dst >= width) return false;
            if (argc > 2u) return ta_bc_valid_args(state, op, argc);
            return (argc < 1u || op->a < width) && (argc < 2u || op->b < width);
        }
        default: {
            if (op->aux >= module->import_count) return false;
            const ta_type *type = module->functions[op->aux].type;
            uint32_t argc = type->count;
            if (argc > 3u) return false;
            if (type->result != TA_VOID && op->dst >= width) return false;
            return (argc < 1u || op->a < width) && (argc < 2u || op->b < width) &&
                   (argc < 3u || op->c < width);
        }
    }
}

/* Whether a function with register code can run as a transactional fast call (ta_run_fast_function): a
 * generic entry, few registers, loop-free, and only instructions whose fast paths read or write a
 * cell. */
static bool ta_bc_fast_shape(const ta_prepared_function *fn)
{
    enum { TA_BC_FAST_OPS = 96 };
    if (fn->type->count < 4 || fn->type->result != TA_I64 || fn->frame_width > TA_FAST_REGISTERS ||
        fn->bc_count > TA_BC_FAST_OPS) return false;
    for (uint32_t k = 0; k < fn->bc_count; ++k) {
        const ta_bc_op *op = &fn->bc[k];
        switch (op->opcode) {
            case TA_BC_JMP: case TA_BC_JMP_FALSE: case TA_BC_JMP_TRUE:
            case TA_BC_JMP_I64_CMP: case TA_BC_JMP_F64_CMP: case TA_BC_JMP_I32_CMP:
                if (op->aux <= k) return false;
                break;
            case TA_BC_NOP: case TA_BC_MOV: case TA_BC_PACK_WORD: case TA_BC_GLOBAL_GET: case TA_BC_GLOBAL_INIT_GET:
            case TA_BC_MODULE_INITIALIZED: case TA_BC_F64_ADD: case TA_BC_F64_SUB: case TA_BC_F64_MUL: case TA_BC_F64_DIV:
            case TA_BC_F64_NEG: case TA_BC_F64_CMP: case TA_BC_I32_ARITH: case TA_BC_I32_CMP: case TA_BC_I32_EQZ:
            case TA_BC_I64_EQ: case TA_BC_I64_NE: case TA_BC_I64_OR: case TA_BC_I64_EXTEND_I32_U: case TA_BC_I32_WRAP_I64:
            case TA_BC_F64_CONVERT_I32_S: case TA_BC_RETURN: case TA_BC_VALUE_NUMBER: case TA_BC_NUMBER_INT32:
            case TA_BC_VALUE_ADD: case TA_BC_VALUE_ARITH: case TA_BC_VALUE_REL: case TA_BC_VALUE_EQUAL:
            case TA_BC_STRING_EQUAL: case TA_BC_VALUE_TRUTH: case TA_BC_VALUE_TYPEOF: case TA_BC_VALUE_READ_FIELD:
            case TA_BC_OBJECT_READ_FIELD: case TA_BC_SHAPE_READ: case TA_BC_CELL_READ: case TA_BC_CELL_WRITE:
            case TA_BC_CLOSURE_CELL: case TA_BC_INTRINSIC_BINDING: case TA_BC_REQUIRE_OBJECT: case TA_BC_CASE_INDEX:
            case TA_BC_REMAINDER: case TA_BC_DEFAULT: case TA_BC_TO_NUMBER: case TA_BC_MAP_GET: case TA_BC_MAP_HAS:
            case TA_BC_ARRAY_READ: case TA_BC_DISPATCH_CALL:
                break;
            default:
                return false;
        }
    }
    return true;
}

/* Validates and loads Backend A register bytecode from tinyscript.bc for every function carried in
 * the section: INVALID for a malformed one, LIMIT when the arena cannot hold a function's. */
static ta_tinyscript_status ta_load_bc_section(ta_tinyscript_module *module, ta_arena *arena, uint32_t dispatch_arity)
{
    ta_input input = {module->bc_records, 0, false};
    uint32_t defined_count = module->function_count - module->import_count;
    uint32_t entry_count = ta_unsigned(&input);
    if (input.failed || entry_count > defined_count) return TA_TINYSCRIPT_INVALID;
    for (uint32_t entry = 0; entry < entry_count; ++entry) {
        uint32_t def_index = ta_unsigned(&input);
        uint32_t root_count = ta_unsigned(&input);
        uint32_t const_count = ta_unsigned(&input);
        uint32_t op_count = ta_unsigned(&input);
        uint32_t arg_count = ta_unsigned(&input);
        uint32_t handler_count = ta_unsigned(&input);
        uint32_t pool_count = ta_unsigned(&input);
        uint32_t suspended_width = ta_unsigned(&input);
        uint32_t dropped = ta_unsigned(&input);
        if (input.failed || def_index >= defined_count || op_count == 0 || arg_count > 0xffffu ||
            handler_count > op_count || pool_count > op_count)
            return TA_TINYSCRIPT_INVALID;
        ta_prepared_function *fn = &ta_preparing_functions(module)[module->import_count + def_index];
        /* A root count past the register window: a function with wide slots, whose window ends with its
         * constants and whose slots from 255 on are roots too (emit-bc.c). A generic entry's dropped
         * lanes are lanes of its type before the callee, its last three parameters. */
        bool wide = root_count > 255u;
        uint32_t kept = fn->local_count - dropped;
        if (fn->bc != NULL || (dropped && (wide || fn->type->count < dropped + 4u)) || dropped > fn->local_count || dropped > UINT8_MAX ||
            root_count < kept || const_count > 255u || root_count > 0xffffu ||
            suspended_width < kept || suspended_width > root_count ||
            (!wide && root_count + const_count > 255u))
            return TA_TINYSCRIPT_INVALID;
        size_t payload_bytes = ((size_t)const_count + pool_count) * 8u + (size_t)op_count * 8u + (size_t)arg_count;
        if (input.position + payload_bytes > input.bytes.length) return TA_TINYSCRIPT_INVALID;
        uint32_t constant_capacity = const_count + 16u;
        if (wide) constant_capacity = const_count;
        else if (root_count + constant_capacity > 255u) constant_capacity = 255u - root_count;
        size_t before = arena->used;
        double *constants = constant_capacity ? ta_allocate(arena, constant_capacity * sizeof *constants, _Alignof(double)) : NULL;
        /* Room for the value of each global its GLOBAL_GETs read, should the registers' room run out:
         * a function with register code runs on nothing else. */
        uint32_t global_reads = 0;
        const uint8_t *op_bytes = input.bytes.data + input.position + ((size_t)const_count + pool_count) * 8u;
        for (uint32_t k = 0; k < op_count; ++k) global_reads += op_bytes[(size_t)k * 8u] == TA_BC_GLOBAL_GET;
        uint32_t pool_capacity = pool_count + global_reads;
        double *pool = pool_capacity ? ta_allocate(arena, pool_capacity * sizeof *pool, _Alignof(double)) : NULL;
        ta_bc_op *ops = ta_allocate(arena, op_count * sizeof *ops, _Alignof(ta_bc_op));
        uint8_t *args = arg_count ? ta_allocate(arena, arg_count, 1) : NULL;
        ta_bc_handler *handlers = handler_count ? ta_allocate(arena, handler_count * sizeof *handlers, _Alignof(ta_bc_handler)) : NULL;
        if ((constant_capacity && !constants) || (pool_capacity && !pool) || !ops || (arg_count && !args) || (handler_count && !handlers)) {
            /* Register code is what runs the function: a prepare workspace too small for it is a
             * limit a larger one meets. */
            return TA_TINYSCRIPT_LIMIT;
        }
        for (uint32_t k = 0; k < const_count; ++k) {
            ta_binary64 value = {.bits = ta_read_u64_le(&input)};
            constants[k] = value.number;
        }
        for (uint32_t k = 0; k < pool_count; ++k) pool[k] = ((ta_binary64){.bits = ta_read_u64_le(&input)}).number;
        for (uint32_t k = 0; k < op_count; ++k) {
            ops[k].opcode = ta_byte(&input);
            ops[k].cost = ta_byte(&input);
            ops[k].dst = ta_byte(&input);
            ops[k].a = ta_byte(&input);
            ops[k].b = ta_byte(&input);
            ops[k].c = ta_byte(&input);
            ops[k].aux = ta_read_u16_le(&input);
        }
        for (uint32_t k = 0; k < arg_count; ++k) args[k] = ta_byte(&input);
        for (uint32_t k = 0; k < handler_count; ++k) {
            uint32_t start = ta_unsigned(&input), end = ta_unsigned(&input), target = ta_unsigned(&input);
            uint8_t destination = ta_byte(&input), tag = ta_byte(&input);
            /* A catch of a tag with one payload, into a register of the function's own. */
            if (start >= end || end > op_count || target >= op_count || ops[target].opcode == TA_BC_FAR_TARGET || destination >= root_count ||
                tag >= module->tag_count || module->tags[tag]->count != 1) return TA_TINYSCRIPT_INVALID;
            handlers[k] = (ta_bc_handler){start, end, target, destination, tag};
        }
        if (input.failed) return TA_TINYSCRIPT_INVALID;
        uint32_t initial_width = root_count + const_count;
        for (uint32_t k = 0; k < arg_count; ++k)
            if (args[k] >= initial_width) return TA_TINYSCRIPT_INVALID;
        /* A far target ends the function as the jump it belongs to would: a far jump or a table. */
        uint8_t last_opcode = ops[op_count - 1u].opcode;
        if (last_opcode == TA_BC_FAR_TARGET) {
            uint32_t owner = ta_bc_target_owner(ops, op_count - 1u);
            last_opcode = owner != UINT32_MAX && (ops[owner].opcode == TA_BC_JMP_FAR || ops[owner].opcode == TA_BC_JMP_TABLE) ?
                TA_BC_JMP : TA_BC_FAR_TARGET;
        }
        if (last_opcode != TA_BC_RETURN && last_opcode != TA_BC_JMP &&
            last_opcode != TA_BC_THROW && last_opcode != TA_BC_TRAP)
            return TA_TINYSCRIPT_INVALID;

        ta_bc_load_state state = {
            .function = fn,
            .ops = ops,
            .constants = constants,
            .root_count = root_count,
            .constant_count = const_count,
            .constant_capacity = constant_capacity,
            .pool = pool,
            .pool_count = pool_count,
            .pool_capacity = pool_capacity,
            .op_count = op_count,
            .arg_count = arg_count,
            .dispatch_arity = dispatch_arity,
            .usable = true,
        };
        for (uint32_t k = 0; k < op_count; ++k)
            if (!ta_bc_validate_op(module, &state, &ops[k])) return TA_TINYSCRIPT_INVALID;
        if (!state.usable) {
            arena->used = before;
            continue;
        }
        fn->bc = ops;
        fn->bc_args = args;
        fn->bc_count = op_count;
        fn->bc_handlers = handlers;
        fn->bc_handler_count = handler_count;
        fn->constants = state.constant_count ? constants : NULL;
        fn->constant_count = state.constant_count;
        fn->pool = pool;
        fn->pool_count = state.pool_count;
        fn->root_count = root_count;
        uint32_t lanes = fn->type->count >= dropped + 4u ? fn->type->count - 4u - dropped : 0;
        fn->dropped_lanes = (uint8_t)dropped;
        fn->lanes = (uint8_t)(lanes < UINT8_MAX ? lanes : UINT8_MAX);
        fn->suspended_width = suspended_width;
        fn->const_base = wide ? 255u - const_count : root_count;
        fn->frame_width = wide ? root_count : root_count + state.constant_count;
        fn->fast_entry = ta_bc_fast_shape(fn);
    }
    return !input.failed && input.position == input.bytes.length ? TA_TINYSCRIPT_OK : TA_TINYSCRIPT_INVALID;
}

/* A program in a block of the request's allocator: sized from the image, and up to twice four times
 * that when the image's tables need more. The block is kept whole, since the module points into it. */
static ta_tinyscript_status ta_prepare_owned(const ta_tinyscript_program_request *request, ta_tinyscript_prepare_result *result)
{
    ta_tinyscript_allocator allocator = request->allocator;
    if (request->image.length > (SIZE_MAX - 262144) / 1024) return TA_TINYSCRIPT_LIMIT;
    size_t bytes = request->image.length * 32 + 262144;
    ta_tinyscript_status status = TA_TINYSCRIPT_LIMIT;
    for (unsigned attempt = 0; attempt < 3 && status == TA_TINYSCRIPT_LIMIT; ++attempt, bytes *= 4) {
        uint8_t *block = allocator.allocate(allocator.context, bytes, 8);
        if (!block) return TA_TINYSCRIPT_LIMIT;
        status = ta_prepare_module(&(ta_prepare_call){.request = &(ta_tinyscript_prepare_request){request->image, {block, bytes, 0}},
            .result = result});
        if (status == TA_TINYSCRIPT_OK) {
            result->module->owner = allocator;
            result->module->owned_bytes = bytes;
            return status;
        }
        allocator.release(allocator.context, block, bytes);
    }
    return status;
}

ta_tinyscript_status ta_tinyscript_program_open(const ta_tinyscript_program_request *request,
                                                ta_tinyscript_program **program,
                                                ta_tinyscript_diagnostic *diagnostic)
{
    if (!program) return TA_TINYSCRIPT_INVALID;
    *program = NULL;
    if (!request || !request->image.data ||
        (!request->workspace.data && (!request->allocator.allocate || !request->allocator.release)))
        return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_prepare_result result = {0};
    ta_tinyscript_status status = request->workspace.data ?
        ta_prepare_module(&(ta_prepare_call){.request = &(ta_tinyscript_prepare_request){request->image, request->workspace},
            .result = &result}) :
        ta_prepare_owned(request, &result);
    if (diagnostic) *diagnostic = result.diagnostic;
    if (status == TA_TINYSCRIPT_OK) ta_program_fingerprint(result.module, request->image);
    if (status == TA_TINYSCRIPT_OK) *program = result.module;
    return status;
}

void ta_tinyscript_program_close(ta_tinyscript_program *program)
{
    /* The module is the block's first allocation, at its start. */
    if (program && program->owned_bytes) program->owner.release(program->owner.context, program, program->owned_bytes);
}

ta_tinyscript_status ta_prepare_module(ta_prepare_call *call)
{
    const ta_tinyscript_prepare_request *request = call->request;
    ta_tinyscript_prepare_result *result = call->result;
    if (request == NULL || result == NULL || request->image.data == NULL ||
        request->workspace.data == NULL) return TA_TINYSCRIPT_INVALID;
    *result = (ta_tinyscript_prepare_result){0};
    ta_arena arena = {request->workspace.data, request->workspace.capacity, 0, NULL};
    ta_tinyscript_module *module = ta_allocate(&arena, sizeof *module, _Alignof(ta_tinyscript_module));
    if (module == NULL) return TA_TINYSCRIPT_LIMIT;
    ta_zero(module, sizeof *module);
    ta_input image = {request->image, 0, false};
    if (!ta_decode_module(&image, module, &arena)) {
        /* With less room left than the failing step may take, the workspace ran out, and a larger
         * one prepares the image. */
        if (!module->refused_section.data &&
            arena.capacity - arena.used < module->decoding_need) {
            result->diagnostic = (ta_tinyscript_diagnostic){
                "the prepare workspace is too small for this image", 0, (uint32_t)image.position, {0}};
            return TA_TINYSCRIPT_LIMIT;
        }
        result->diagnostic = (ta_tinyscript_diagnostic){ta_refusal(module, &arena), 0, (uint32_t)image.position, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    /* A privileged intrinsic is the built-ins' own (d-bc-builtins): no other image imports one. */
    for (uint32_t i = 0; !call->builtins && i < module->import_count; ++i)
        for (uint32_t k = 0; k < TA_PRIVILEGED_INTRINSICS; ++k)
            if (module->imports[i] == ta_privileged_intrinsics[k]) {
                result->diagnostic = (ta_tinyscript_diagnostic){"the image imports an intrinsic only the built-ins may import", 0, 0, {0}};
                return TA_TINYSCRIPT_INVALID;
            }
    if (!ta_index_regexps(module, &arena)) {
        result->diagnostic = (ta_tinyscript_diagnostic){"invalid regular expression program in the image", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    if (!ta_index_namespaces(module, &arena)) {
        result->diagnostic = (ta_tinyscript_diagnostic){"invalid module namespace descriptor in the image", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    uint32_t dispatch_arity = module->plain_dispatch ? module->functions[module->dispatch - 1].type->count - 3u : 0;
    ta_tinyscript_status loaded = module->bc_records.length ? ta_load_bc_section(module, &arena, dispatch_arity) : TA_TINYSCRIPT_OK;
    if (loaded != TA_TINYSCRIPT_OK) {
        result->diagnostic = (ta_tinyscript_diagnostic){loaded == TA_TINYSCRIPT_LIMIT ?
            "the prepare workspace is too small for this image" : "invalid tinyscript.bc section", 0, 0, {0}};
        return loaded;
    }
    /* The functions without register code are decoded (disassemble reads them; a WebAssembly host
     * runs them), unless their body is the stub of a function only register code runs
     * (ta_tree_attempt): never prepare a stub. */
    static const uint8_t stub[] = {TA_OP_UNREACHABLE, TA_OP_END};
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        ta_bytes pending = module->bodies ? module->bodies[i - module->import_count] : (ta_bytes){0};
        bool stubbed = module->functions[i].bc == NULL && ta_equal(pending, (ta_bytes){stub, sizeof stub});
        if (!stubbed && (module->functions[i].bc != NULL || ta_decode_pending(module, i, &arena))) continue;
        if (stubbed || arena.capacity - arena.used < module->decoding_need) {
            result->diagnostic = (ta_tinyscript_diagnostic){"the prepare workspace is too small for this image", 0, 0, {0}};
            return TA_TINYSCRIPT_LIMIT;
        }
        result->diagnostic = (ta_tinyscript_diagnostic){"invalid function body in the image", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    ta_prepare_literal_index(module, &arena);
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        ta_prepared_function *fn = &ta_preparing_functions(module)[i];
        if (fn->bc != NULL) continue;
        fn->root_count = fn->local_count;
        fn->frame_width = fn->local_count;
    }
    /* The plain dispatch's calls get their opcode. */
    for (uint32_t i = module->import_count; module->plain_dispatch && i < module->function_count; ++i) {
        ta_prepared_function *fn = &ta_preparing_functions(module)[i];
        const ta_type *actual = fn->type, *expected = &module->types[module->plain_dispatch->argument];
        fn->dispatch_match = actual == expected || (actual->result == expected->result &&
            ta_equal((ta_bytes){actual->arguments, actual->count}, (ta_bytes){expected->arguments, expected->count}));
        for (uint32_t j = 0; j < fn->count; ++j) {
            ta_instruction *op = &ta_preparing_instructions(fn)[j];
            if (op->opcode != TA_OP_CALL || op->argument + 1 != module->dispatch) continue;
            op->opcode = TA_OP_DISPATCH_CALL;
        }
    }
    if (!call->linked && !ta_build_image(module, &arena)) {
        result->diagnostic = (ta_tinyscript_diagnostic){"the prepare workspace is too small for this image", 0, 0, {0}};
        return TA_TINYSCRIPT_LIMIT;
    }
    module->slot_functions = module->functions;
    call->used = arena.used;
    result->module = module;
    return TA_TINYSCRIPT_OK;
}

/* The exact bits of a number, as hexadecimal: no hosted formatter renders the float. */
static void ta_write_bits(ta_writer *writer, ta_binary64 value)
{
    static const char digits[] = "0123456789abcdef";
    ta_write_text(writer, "0x");
    for (int shift = 60; shift >= 0; shift -= 4) ta_write_byte(writer, (uint8_t)digits[(value.bits >> shift) & 15]);
}

static const char *const ta_bc_names[TA_BC_OPCODE_COUNT] = {
    [TA_BC_NOP] = "nop", [TA_BC_MOV] = "mov", [TA_BC_GLOBAL_GET] = "global_get", [TA_BC_GLOBAL_SET] = "global_set",
    [TA_BC_GLOBAL_INIT_GET] = "global_init_get", [TA_BC_PACK_WORD] = "pack_word", [TA_BC_F64_ADD] = "f64_add",
    [TA_BC_F64_SUB] = "f64_sub", [TA_BC_F64_MUL] = "f64_mul", [TA_BC_F64_DIV] = "f64_div", [TA_BC_F64_NEG] = "f64_neg",
    [TA_BC_F64_CMP] = "f64_cmp", [TA_BC_I32_ARITH] = "i32_arith", [TA_BC_I32_CMP] = "i32_cmp", [TA_BC_I32_EQZ] = "i32_eqz",
    [TA_BC_I64_EQ] = "i64_eq", [TA_BC_I64_NE] = "i64_ne", [TA_BC_I64_OR] = "i64_or",
    [TA_BC_I64_EXTEND_I32_U] = "i64_extend_i32_u", [TA_BC_I32_WRAP_I64] = "i32_wrap_i64",
    [TA_BC_F64_CONVERT_I32_S] = "f64_convert_i32_s", [TA_BC_JMP] = "jmp", [TA_BC_JMP_FALSE] = "jmp_false",
    [TA_BC_JMP_TRUE] = "jmp_true", [TA_BC_JMP_I64_CMP] = "jmp_i64_cmp", [TA_BC_JMP_F64_CMP] = "jmp_f64_cmp",
    [TA_BC_JMP_I32_CMP] = "jmp_i32_cmp", [TA_BC_RETURN] = "return", [TA_BC_VALUE_NUMBER] = "value_number",
    [TA_BC_VALUE_ADD] = "value_add", [TA_BC_VALUE_ARITH] = "value_arith", [TA_BC_VALUE_REL] = "value_rel",
    [TA_BC_VALUE_EQUAL] = "value_equal", [TA_BC_VALUE_TRUTH] = "value_truth", [TA_BC_NUMBER_INT32] = "number_int32",
    [TA_BC_VALUE_READ_FIELD] = "value_read_field", [TA_BC_OBJECT_READ_FIELD] = "object_read_field",
    [TA_BC_SHAPE_READ] = "shape_read", [TA_BC_SHAPE_WRITE] = "shape_write", [TA_BC_CELL_READ] = "cell_read",
    [TA_BC_CELL_WRITE] = "cell_write", [TA_BC_CLOSURE_CELL] = "closure_cell", [TA_BC_INTRINSIC_BINDING] = "intrinsic_binding",
    [TA_BC_STATIC_ORIGINAL] = "static_original", [TA_BC_GLOBAL_OBJECT] = "global_object",
    [TA_BC_REQUIRE_OBJECT] = "require_object", [TA_BC_RESUME_KIND] = "resume_kind", [TA_BC_DISPATCH_SLOT] = "dispatch_slot",
    [TA_BC_CASE_INDEX] = "case_index", [TA_BC_MODULE_INITIALIZED] = "module_initialized",
    [TA_BC_PROPERTY_READ] = "property_read", [TA_BC_PROPERTY_WRITE] = "property_write", [TA_BC_PROPERTY_HAS] = "property_has",
    [TA_BC_REMAINDER] = "remainder", [TA_BC_CALL_UNARY] = "call_unary", [TA_BC_DEFAULT] = "default",
    [TA_BC_TO_NUMBER] = "to_number", [TA_BC_MAP_GET] = "map_get", [TA_BC_MAP_HAS] = "map_has", [TA_BC_ITER_STEP] = "iter_step",
    [TA_BC_ARRAY_NEW] = "array_new", [TA_BC_ARRAY_APPEND] = "array_append", [TA_BC_ARRAY_READ] = "array_read",
    [TA_BC_ARRAY_WRITE] = "array_write", [TA_BC_ARRAY_LENGTH] = "array_length", [TA_BC_SHAPE_LITERAL] = "shape_literal",
    [TA_BC_OBJECT_LITERAL] = "object_literal", [TA_BC_STRING_EQUAL] = "string_equal", [TA_BC_VALUE_TYPEOF] = "value_typeof",
    [TA_BC_INSTANCE_METHOD] = "instance_method", [TA_BC_ORDINARY_INSTANCE] = "ordinary_instance",
    [TA_BC_CELL_NEW] = "cell_new", [TA_BC_CELL_INIT] = "cell_init", [TA_BC_CLOSURE_NEW] = "closure_new",
    [TA_BC_CLOSURE_CAPTURE] = "closure_capture", [TA_BC_OBJECT_DEFINE] = "object_define",
    [TA_BC_CALL_INTRINSIC] = "call_intrinsic", [TA_BC_CALL_GUEST] = "call_guest", [TA_BC_DISPATCH_CALL] = "dispatch_call",
    [TA_BC_THROW] = "throw", [TA_BC_TRAP] = "trap", [TA_BC_SCALAR] = "scalar", [TA_BC_CALL_INDIRECT] = "call_indirect",
    [TA_BC_CONST] = "const", [TA_BC_WIDE_GET] = "wide_get", [TA_BC_WIDE_SET] = "wide_set",
    [TA_BC_JMP_FAR] = "jmp_far", [TA_BC_JMP_FALSE_FAR] = "jmp_false_far", [TA_BC_JMP_TRUE_FAR] = "jmp_true_far",
    [TA_BC_JMP_I64_CMP_FAR] = "jmp_i64_cmp_far", [TA_BC_JMP_F64_CMP_FAR] = "jmp_f64_cmp_far",
    [TA_BC_JMP_I32_CMP_FAR] = "jmp_i32_cmp_far", [TA_BC_JMP_TABLE] = "jmp_table", [TA_BC_FAR_TARGET] = "far_target",
};

/* A function's register code, as prepare loaded it: its constants by register, its catches, then
 * each instruction's fields (what they name depends on the opcode) and a jump's target. */
static void ta_disassemble_register_code(ta_writer *writer, const ta_prepared_function *function)
{
    ta_write_text(writer, "  registers=");
    ta_write_decimal(writer, function->frame_width);
    ta_write_text(writer, " constants=");
    ta_write_decimal(writer, function->constant_count);
    ta_write_text(writer, "\n");
    for (uint32_t k = 0; k < function->constant_count; ++k) {
        ta_write_text(writer, "  r");
        ta_write_decimal(writer, function->const_base + k);
        ta_write_text(writer, " = ");
        ta_write_bits(writer, (ta_binary64){.number = function->constants[k]});
        ta_write_text(writer, "\n");
    }
    for (uint32_t k = 0; k < function->pool_count; ++k) {
        ta_write_text(writer, "  pool ");
        ta_write_decimal(writer, k);
        ta_write_text(writer, " = ");
        ta_write_bits(writer, (ta_binary64){.number = function->pool[k]});
        ta_write_text(writer, "\n");
    }
    for (uint32_t k = 0; k < function->bc_handler_count; ++k) {
        const ta_bc_handler *handler = &function->bc_handlers[k];
        ta_write_text(writer, "  catch ");
        ta_write_decimal(writer, handler->start);
        ta_write_text(writer, "..");
        ta_write_decimal(writer, handler->end);
        ta_write_text(writer, " tag=");
        ta_write_decimal(writer, handler->tag);
        ta_write_text(writer, " into r");
        ta_write_decimal(writer, handler->destination);
        ta_write_text(writer, " -> ");
        ta_write_decimal(writer, handler->target);
        ta_write_text(writer, "\n");
    }
    for (uint32_t pc = 0; pc < function->bc_count; ++pc) {
        const ta_bc_op *op = &function->bc[pc];
        const uint8_t fields[] = {op->dst, op->a, op->b, op->c};
        static const char *const labels[] = {" d=", " a=", " b=", " c="};
        ta_write_text(writer, "  ");
        ta_write_decimal(writer, pc);
        ta_write_text(writer, "  ");
        ta_write_text(writer, ta_bc_names[op->opcode]);
        for (unsigned f = 0; f < 4; ++f) {
            ta_write_text(writer, labels[f]);
            ta_write_decimal(writer, fields[f]);
        }
        bool jump = op->opcode >= TA_BC_JMP && op->opcode <= TA_BC_JMP_I32_CMP;
        bool far = op->opcode >= TA_BC_JMP_FAR && op->opcode <= TA_BC_JMP_I32_CMP_FAR;
        ta_write_text(writer, jump || far ? " -> " : " aux=");
        ta_write_decimal(writer, far ? ta_bc_wide_operand(op + 1) : op->aux);
        ta_write_text(writer, "\n");
    }
}

/* A function that runs on register code shows it; any other its stack instructions. */
static void ta_disassemble_function(ta_writer *writer, const ta_prepared_function *function, uint32_t index)
{
    ta_write_text(writer, "func ");
    ta_write_decimal(writer, index);
    if (function->name.length != 0) {
        ta_write_text(writer, " ");
        ta_write(writer, function->name);
    }
    ta_write_text(writer, "\n");
    if (function->bc != NULL) {
        ta_disassemble_register_code(writer, function);
        return;
    }
    for (uint32_t offset = 0; offset < function->count; ++offset) {
        const ta_instruction *instruction = &function->instructions[offset];
        ta_write_text(writer, "  ");
        ta_write_decimal(writer, offset);
        ta_write_text(writer, "  ");
        uint8_t opcode = instruction->opcode == TA_OP_DISPATCH_CALL ? (uint8_t)TA_OP_CALL : instruction->opcode;
        ta_write_text(writer, ta_instructions[opcode].name);
        uint8_t operand = ta_instructions[opcode].operand;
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
    if (!writer.failed) return TA_TINYSCRIPT_OK;
    /* Short: the listing counted, its length the capacity it needs. */
    ta_buffer counted = ta_counting_buffer();
    writer = (ta_writer){&counted, false};
    for (uint32_t index = 0; index < module->function_count; ++index)
        ta_disassemble_function(&writer, &module->functions[index], index);
    output->length = ta_counted(&counted);
    return TA_TINYSCRIPT_LIMIT;
}
