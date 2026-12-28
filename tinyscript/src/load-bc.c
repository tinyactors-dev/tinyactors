/* Native declarations, register validation and explicit dispatch policy. No WebAssembly decoding. */
#include "runtime.h"

static bool ta_value_type(uint8_t kind)
{
    return kind == TA_NUMBER || kind == TA_BOOLEAN || kind == TA_I64 || kind == TA_F32;
}

static uint64_t ta_native_bits(ta_input *input)
{
    uint64_t bits = 0;
    for (uint32_t index = 0; index < 8; ++index) bits |= (uint64_t)ta_byte(input) << (index * 8);
    return bits;
}

static bool ta_native_signature(ta_input *input, ta_type *type)
{
    uint32_t count = ta_unsigned(input);
    uint8_t result = ta_byte(input);
    if (count > TA_LITERAL_FIELDS + 1 || (result != TA_VOID && !ta_value_type(result))) return false;
    ta_bytes arguments = ta_slice(input, count);
    if (input->failed) return false;
    for (uint32_t i = 0; i < count; ++i) if (!ta_value_type(arguments.data[i])) return false;
    *type = (ta_type){.arguments = arguments.data, .count = (uint8_t)count, .result = result};
    return true;
}

static bool ta_native_import(const ta_type *type, uint32_t intrinsic)
{
    if (intrinsic >= TA_ALL_INTRINSICS) return false;
    unsigned signature = ta_intrinsics[intrinsic].type;
    if (type->result != ta_signatures[signature].result) return false;
    uint32_t count = ta_signatures[signature].count;
    if (ta_signatures[signature].frame) {
        if (type->count < count || type->count > TA_MAX_PARAMETERS || type->arguments[type->count - 1] != TA_BOOLEAN) return false;
        for (uint32_t i = 0; i + 1 < type->count; ++i) if (type->arguments[i] != TA_I64) return false;
        return true;
    }
    if (type->count < count || (!ta_signatures[signature].repeat_last && type->count != count) ||
        !ta_equal((ta_bytes){type->arguments, count}, (ta_bytes){ta_signatures[signature].arguments, count})) return false;
    for (uint32_t i = count; i < type->count; ++i)
        if (!count || type->arguments[i] != type->arguments[count - 1]) return false;
    return true;
}

typedef struct { ta_arena *arena; ta_tinyscript_module *module; } ta_native_memory;

static void *ta_native_allocate(ta_native_memory *memory, size_t count, size_t alignment)
{
    void *storage = ta_allocate(memory->arena, count, alignment);
    if (!storage) memory->module->decoding_need = SIZE_MAX;
    return storage;
}

bool ta_decode_native(ta_input *input, ta_tinyscript_module *module, ta_arena *arena)
{
    static const uint8_t header[] = {'T', 'S', 'B', 0, 1, 0, 0, 0};
    static const uint8_t payload[] = {TA_I64};
    if (!ta_equal(ta_slice(input, sizeof header), (ta_bytes){header, sizeof header})) return false;
    module->native_image = true;
    ta_native_memory memory = {arena, module};
    uint32_t imports = ta_unsigned(input), definitions = ta_unsigned(input), width = ta_unsigned(input);
    if (input->failed || imports > TA_ALL_INTRINSICS + TA_LITERAL_FIELDS || definitions > input->bytes.length ||
        width < 4 || width > TA_MAX_PARAMETERS || definitions > UINT32_MAX - 2u ||
        imports > UINT32_MAX - definitions - 2u) return false;
    uint32_t count = imports + definitions;
    module->types = ta_native_allocate(&memory, (size_t)(count + 2u) * sizeof(ta_type), _Alignof(ta_type));
    uint8_t *lanes = ta_native_allocate(&memory, width, 1);
    if (!module->types || !lanes) return false;
    module->functions = ta_native_allocate(&memory, (size_t)count * sizeof *module->functions, _Alignof(ta_prepared_function));
    if (module->functions == NULL) return false;
    ta_zero(ta_preparing_functions(module), (size_t)count * sizeof *module->functions);
    module->decoding_need = 0;
    module->type_count = count + 2u;
    module->function_count = count;
    module->import_count = imports;
    for (uint32_t k = 0; k < width; ++k) lanes[k] = k + 1u == width ? TA_BOOLEAN : TA_I64;
    ta_preparing_types(module)[0] = (ta_type){.arguments = lanes, .count = (uint8_t)width, .result = TA_I64};
    ta_preparing_types(module)[count + 1u] = (ta_type){.arguments = payload, .count = 1, .result = TA_VOID};
    for (uint32_t i = 0; i < count; ++i) {
        ta_prepared_function *fn = &ta_preparing_functions(module)[i];
        ta_type *type = &ta_preparing_types(module)[i + 1u];
        uint32_t intrinsic = i < imports ? ta_unsigned(input) : 0;
        if (intrinsic >= TA_ALL_INTRINSICS + TA_LITERAL_FIELDS || !ta_native_signature(input, type)) return false;
        fn->type = type;
        if (i < imports) {
            uint32_t operation = intrinsic < TA_ALL_INTRINSICS ? intrinsic : TA_INTRINSIC_SHAPE_LITERAL;
            if (!ta_native_import(type, operation) || (intrinsic >= TA_ALL_INTRINSICS &&
                type->count != 2u + intrinsic - TA_ALL_INTRINSICS)) return false;
            module->imports[i] = (uint16_t)operation;
            fn->name = ta_text(ta_intrinsics[operation].name);
            continue;
        }
        uint32_t locals = ta_unsigned(input);
        if (type->count > TA_MAX_PARAMETERS || locals > TA_MAX_LOCALS - type->count) return false;
        ta_bytes extra = ta_slice(input, locals);
        if (input->failed) return false;
        uint8_t *types = ta_native_allocate(&memory, (size_t)type->count + locals + 1u, 1);
        if (!types) return false;
        ta_copy(types, type->arguments, type->count);
        ta_copy(types + type->count, extra.data, locals);
        for (uint32_t k = 0; k < locals; ++k) if (!ta_value_type(extra.data[k])) return false;
        fn->local_types = types;
        fn->local_count = type->count + locals;
        fn->name = ta_read_name(input);
    }
    uint32_t capacity = 4;
    while (capacity < (uint64_t)definitions * 2u) {
        if (capacity > UINT32_MAX / 2u) return false;
        capacity *= 2u;
    }
    uint32_t *exports = ta_native_allocate(&memory, (size_t)capacity * sizeof *exports, _Alignof(uint32_t));
    if (!exports) return false;
    ta_zero(exports, (size_t)capacity * sizeof *exports);
    module->export_index = exports;
    module->export_mask = capacity - 1u;
    for (uint32_t i = imports; i < count; ++i) {
        ta_bytes name = module->functions[i].name;
        if (!name.length) continue;
        uint32_t slot = ta_export_hash(name) & module->export_mask;
        while (exports[slot]) {
            if (ta_equal(module->functions[exports[slot] - 1u].name, name)) return false;
            slot = (slot + 1u) & module->export_mask;
        }
        exports[slot] = i + 1u;
    }
    uint32_t globals = ta_unsigned(input);
    if (input->failed || globals > (input->bytes.length - input->position) / 10u) return false;
    module->global_count = globals;
    module->globals = ta_native_allocate(&memory, (size_t)globals * sizeof(ta_global), _Alignof(ta_global));
    if (globals && !module->globals) return false;
    for (uint32_t i = 0; i < globals; ++i) {
        uint8_t type = ta_byte(input), writable = ta_byte(input);
        ta_binary64 initial = {.bits = ta_native_bits(input)};
        if (!ta_value_type(type) || writable > 1) return false;
        /* Integer globals use the runtime's numeric carrier, not the image's integer bits. */
        if (type == TA_BOOLEAN) initial.number = (double)(int32_t)initial.bits;
        ta_preparing_globals(module)[i] = (ta_global){initial, writable ? ++module->mutable_globals : 0, type};
    }
    uint32_t slots = ta_unsigned(input);
    if (input->failed || slots > input->bytes.length - input->position) return false;
    if (slots) {
        ta_funcref_table *table = ta_native_allocate(&memory, sizeof *table, _Alignof(ta_funcref_table));
        uint32_t *references = ta_native_allocate(&memory, (size_t)slots * sizeof *references, _Alignof(uint32_t));
        if (!table || !references) return false;
        *table = (ta_funcref_table){references, slots};
        module->tables = table;
        module->table_count = 1;
        for (uint32_t k = 0; k < slots; ++k) {
            references[k] = ta_unsigned(input);
            if (references[k] && (references[k] <= imports || references[k] > count)) return false;
        }
    }
    module->start_function = ta_unsigned(input);
    uint8_t tag = ta_byte(input), exported = ta_byte(input);
    if (tag > 1 || exported > 1) return false;
    module->memory_exported = exported != 0;
    module->pages = ta_unsigned(input);
    module->maximum_pages = 65536;
    module->data = ta_slice(input, ta_unsigned(input));
    module->memory_declared = exported || module->data.length;
    if (module->pages > 65536 || module->data.length > (uint64_t)module->pages * TA_PAGE_BYTES) return false;
    if (tag) {
        const ta_type **tags = ta_native_allocate(&memory, sizeof *tags, _Alignof(const ta_type *));
        if (!tags) return false;
        tags[0] = &module->types[count + 1u];
        module->tags = tags;
        module->tag_count = module->exception_tag = 1;
    }
    uint8_t bypass = ta_byte(input), native = ta_byte(input);
    uint32_t hooks = ta_unsigned(input);
    if (bypass > 1 || native > 1 || hooks > 4 || (hooks && !bypass && !native)) return false;
    module->plain_native_dispatch = native != 0;
    module->dispatch_hook_count = (uint8_t)hooks;
    for (uint32_t i = 0; i < hooks; ++i) {
        uint32_t hook = ta_unsigned(input);
        if (!hook || hook >= TA_NATIVE_COUNT) return false;
        for (uint32_t k = 0; k < i; ++k) if (module->dispatch_hook_natives[k] == hook) return false;
        module->dispatch_hook_natives[i] = hook;
    }
    while (!input->failed && input->position < input->bytes.length) {
        ta_input record = {.bytes = ta_slice(input, ta_unsigned(input))};
        if (input->failed || !ta_custom_section(&record, module)) return false;
    }
    if (input->failed || !module->explicit_abi || (definitions && !module->bc_records.data) || !ta_finish_abi(module) ||
        !ta_bind_source_text(module, arena) || !ta_prepare_layouts(module, arena)) return false;
    if (module->start_function) {
        if (module->start_function <= imports || module->start_function > count) return false;
        const ta_type *type = module->functions[module->start_function - 1u].type;
        if (type->count || type->result != TA_VOID) return false;
    }
    if (native && !module->dispatch) return false;
    if (bypass) {
        if (!module->dispatch || !slots || slots < 2 || module->functions[module->dispatch - 1u].type->count + 1u != width)
            return false;
        if (native) {
            uint32_t ref = module->tables[0].slots[1];
            if (!ref) return false;
            const ta_type *type = module->functions[ref - 1u].type;
            if (type->result != TA_I64 || !ta_equal((ta_bytes){type->arguments, type->count}, (ta_bytes){lanes, width})) return false;
        }
        module->dispatch_bypass = true;
    }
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
    return ta_instructions[opcode].scalar_arity;
}

/* Whether a fused instruction's operator in c is one the emitter writes for that instruction. */
static bool ta_bc_valid_operator(uint8_t opcode, uint8_t operator)
{
    switch (opcode) {
        case TA_BC_F64_CMP: case TA_BC_JMP_F64_CMP: case TA_BC_JMP_F64_CMP_FAR:
            return ta_bc_is_f64_cmp(operator);
        case TA_BC_I32_ARITH:
            return ta_bc_is_i32_arith(operator);
        case TA_BC_I32_CMP: case TA_BC_JMP_I32_CMP: case TA_BC_JMP_I32_CMP_FAR:
            return ta_bc_is_i32_cmp(operator);
        case TA_BC_JMP_I64_CMP: case TA_BC_JMP_I64_CMP_FAR:
            return operator == TA_OP_I64_EQ || operator == TA_OP_I64_NE;
        default:
            return true;
    }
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
            return op->dst < width && op->a < width && op->b < width;
        case TA_BC_F64_CMP: case TA_BC_I32_ARITH: case TA_BC_I32_CMP:
            return ta_bc_valid_operator(op->opcode, op->c) && op->dst < width && op->a < width && op->b < width;
        case TA_BC_F64_NEG: case TA_BC_I32_EQZ: case TA_BC_I64_EXTEND_I32_U:
        case TA_BC_I32_WRAP_I64: case TA_BC_F64_CONVERT_I32_S:
            return op->dst < width && op->a < width;
        case TA_BC_JMP:
            return ta_bc_valid_target(state, op->aux) && (op->c == 0 || (op->dst < width && op->a < width));
        case TA_BC_JMP_FALSE: case TA_BC_JMP_TRUE:
            return ta_bc_valid_target(state, op->aux) && op->a < width;
        case TA_BC_JMP_I64_CMP: case TA_BC_JMP_F64_CMP: case TA_BC_JMP_I32_CMP:
            return ta_bc_valid_target(state, op->aux) && ta_bc_valid_operator(op->opcode, op->c) &&
                   op->a < width && op->b < width;
        case TA_BC_JMP_FAR: case TA_BC_JMP_FALSE_FAR: case TA_BC_JMP_TRUE_FAR:
        case TA_BC_JMP_I64_CMP_FAR: case TA_BC_JMP_F64_CMP_FAR: case TA_BC_JMP_I32_CMP_FAR: {
            uint32_t at = (uint32_t)(op - state->ops);
            if (at + 1u >= state->op_count || op[1].opcode != TA_BC_FAR_TARGET || !ta_bc_valid_target(state, ta_bc_wide_operand(op + 1)) ||
                !ta_bc_valid_operator(op->opcode, op->c))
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
        case TA_BC_RETURN_MULTI: {
            uint32_t count = op->a;
            if (count < 2u || count > TA_LITERAL_FIELDS || state->function->type->result != TA_VOID ||
                op->b != 0 || op->c != 0 || op->aux != 0) return false;
            return (uint32_t)op->dst + count <= 255u && (uint32_t)op->dst + count <= width;
        }
        case TA_BC_CALL_GUEST_MULTI: {
            uint32_t count = op->dst, argc = op->c;
            if (count < 2u || count > TA_LITERAL_FIELDS || argc > TA_MAX_PARAMETERS) return false;
            if (op->aux < module->import_count || op->aux >= module->function_count) return false;
            uint32_t offset = ta_bc_args_offset(op);
            return offset <= state->arg_count && count + argc <= state->arg_count - offset;
        }
        case TA_BC_SHAPE_WRITE:
        case TA_BC_SHAPE_LITERAL:
            if (op->dst >= width || op->aux >= module->import_count ||
                ta_bc_intrinsic_opcode(module->imports[op->aux]) != op->opcode) return false;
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
            /* A fused instruction: its import the intrinsic it stands for, whose signature the imports
             * section checked, so the registers it reads and writes are the ones bounded here. */
            if (op->aux >= module->import_count || ta_bc_intrinsic_opcode(module->imports[op->aux]) != op->opcode) return false;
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
            case TA_BC_CLOSURE_CELL: case TA_BC_CLOSURE_VALUE: case TA_BC_INTRINSIC_BINDING: case TA_BC_REQUIRE_OBJECT: case TA_BC_CASE_INDEX:
            case TA_BC_REMAINDER: case TA_BC_DEFAULT: case TA_BC_TO_NUMBER: case TA_BC_MAP_GET: case TA_BC_MAP_HAS:
            case TA_BC_ARRAY_READ: case TA_BC_DISPATCH_CALL:
                break;
            default:
                return false;
        }
    }
    return true;
}

/* A private multi-result entry's arity, from its return_multi instructions: 0 for an ordinary
 * function, UINT32_MAX when its returns disagree or mix ordinary and multi returns. */
static uint32_t ta_bc_private_arity(const ta_prepared_function *fn)
{
    if (fn == NULL || fn->bc == NULL) return 0;
    uint32_t arity = 0;
    bool multi = false, single = false;
    for (uint32_t k = 0; k < fn->bc_count; ++k) {
        const ta_bc_op *op = &fn->bc[k];
        if (op->opcode == TA_BC_RETURN_MULTI) {
            if (multi && arity != op->a) return UINT32_MAX;
            multi = true;
            arity = op->a;
        } else if (op->opcode == TA_BC_RETURN) {
            single = true;
        }
    }
    if (multi && single) return UINT32_MAX;
    return !multi ? 0 : arity >= 2u && arity <= TA_LITERAL_FIELDS ? arity : UINT32_MAX;
}

/* Whether a definition is a private multi-result entry: unexported, untabled, not the start,
 * dispatch or a driver, with a void ordinary result and the private arity. */
static bool ta_bc_private_target(const ta_tinyscript_module *module, uint32_t index, uint32_t arity)
{
    if (arity < 2u || arity > TA_LITERAL_FIELDS || index < module->import_count || index >= module->function_count)
        return false;
    const ta_prepared_function *fn = &module->functions[index];
    if (fn->type == NULL || fn->type->result != TA_VOID || fn->dropped_lanes != 0 || fn->name.length != 0 ||
        fn->continuation != TA_CONTINUATION_NONE || fn->callable_kind != 0 || fn->source_signature != NULL)
        return false;
    if (module->start_function == index + 1u || module->dispatch == index + 1u ||
        module->definition_driver == index + 1u || module->own_value_driver == index + 1u ||
        module->iterable_driver == index + 1u) return false;
    for (uint32_t t = 0; t < module->table_count; ++t)
        for (uint32_t slot = 0; slot < module->tables[t].length; ++slot)
            if (module->tables[t].slots[slot] == index + 1u) return false;
    for (uint32_t i = 0; i < module->import_count; ++i)
        if (module->functions[i].coercion == index + 1u) return false;
    return true;
}

/* Validates and loads Backend A register bytecode from tinyscript.bc for every function carried in
 * the section: INVALID for a malformed one, LIMIT when the arena cannot hold a function's. */
ta_tinyscript_status ta_load_bc_section(ta_tinyscript_module *module, ta_arena *arena, uint32_t dispatch_arity)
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
        if (last_opcode != TA_BC_RETURN && last_opcode != TA_BC_RETURN_MULTI && last_opcode != TA_BC_JMP &&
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
    if (input.failed || input.position != input.bytes.length) return TA_TINYSCRIPT_INVALID;
    /* Private multi-result entries: each definition's arity is computed once, so every call is
     * checked against its callee without rescanning it. */
    size_t mark = arena->used;
    uint8_t *arities = defined_count ? ta_allocate(arena, defined_count, 1) : NULL;
    if (defined_count && arities == NULL) return TA_TINYSCRIPT_LIMIT;
    for (uint32_t i = 0; i < defined_count; ++i) {
        uint32_t index = module->import_count + i;
        uint32_t arity = ta_bc_private_arity(&module->functions[index]);
        if (arity == UINT32_MAX || (arity != 0 && !ta_bc_private_target(module, index, arity))) {
            arena->used = mark;
            return TA_TINYSCRIPT_INVALID;
        }
        arities[i] = (uint8_t)arity;
    }
    for (uint32_t i = 0; i < defined_count; ++i) {
        const ta_prepared_function *fn = &module->functions[module->import_count + i];
        if (fn->bc == NULL) continue;
        uint32_t direct_limit = fn->root_count > 255u ? 255u : fn->frame_width;
        for (uint32_t k = 0; k < fn->bc_count; ++k) {
            const ta_bc_op *op = &fn->bc[k];
            if (op->opcode == TA_BC_RETURN_MULTI) {
                if ((uint32_t)op->dst + op->a > direct_limit || (uint32_t)op->dst + op->a > fn->frame_width) {
                    arena->used = mark;
                    return TA_TINYSCRIPT_INVALID;
                }
            } else if (op->opcode == TA_BC_CALL_GUEST) {
                if (op->aux >= module->import_count && op->aux < module->function_count &&
                    arities[op->aux - module->import_count] != 0) {
                    arena->used = mark;
                    return TA_TINYSCRIPT_INVALID;
                }
            } else if (op->opcode == TA_BC_CALL_GUEST_MULTI) {
                if (op->aux < module->import_count || op->aux >= module->function_count) {
                    arena->used = mark;
                    return TA_TINYSCRIPT_INVALID;
                }
                uint32_t arity = arities[op->aux - module->import_count];
                const ta_prepared_function *callee = &module->functions[op->aux];
                if (arity < 2u || arity != op->dst || callee->type->count != op->c || callee->dropped_lanes != 0 ||
                    callee->type->count > callee->root_count || callee->type->count > callee->frame_width) {
                    arena->used = mark;
                    return TA_TINYSCRIPT_INVALID;
                }
                uint32_t offset = ta_bc_args_offset(op);
                for (uint32_t r = 0; r < op->dst; ++r)
                    if (fn->bc_args[offset + r] >= fn->const_base) {
                        arena->used = mark;
                        return TA_TINYSCRIPT_INVALID;
                    }
                for (uint32_t r = 0; r < op->c; ++r)
                    if (fn->bc_args[offset + op->dst + r] >= direct_limit) {
                        arena->used = mark;
                        return TA_TINYSCRIPT_INVALID;
                    }
            }
        }
    }
    arena->used = mark;
    return TA_TINYSCRIPT_OK;
}
