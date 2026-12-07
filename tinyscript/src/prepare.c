/* Image preparation: ABI and callable records, literal layouts. */
#include "runtime.h"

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
        /* An adapter converts two neighbouring arguments at most, so the dispatch checks two. */
        unsigned mask = ta_intrinsics[module->imports[slot]].coerce_mask, offset = mask > 3u ? 1 : 0;
        if ((mask >> offset) > 3u || offset >= import->type->count) return false;
        import->coercion_depth = (uint8_t)(import->type->count - offset);
        import->coercion_mask = (uint8_t)(mask >> offset);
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
        /* Version 1 has no argument reach: every argument is read, so a wide spread call refuses. */
        uint8_t reach = module->callable_version >= 2 ? ta_byte(&entries) : 0;
        if (entries.failed || reach > TA_SOURCE_PARAMETERS + 1 || !module->table_count || slot < TA_FIRST_GUEST_SLOT ||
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
        fn->argument_reach = reach;
    }
    return true;
}

bool ta_bind_source_text(ta_tinyscript_module *module, ta_arena *arena)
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
typedef struct {
    const ta_instruction *instructions;
    uint32_t position, limit;
} ta_dispatch_scan;

/* Matches ta_value_is_native(id): local.get 1; i64.const (TA_NATIVE | id); i64.eq. */
static bool ta_match_native_guard(ta_dispatch_scan *scan, uint32_t *native_id)
{
    if (scan->limit - scan->position < 3) return false;
    const ta_instruction *op = scan->instructions + scan->position;
    if (op[0].opcode != TA_OP_LOCAL_GET || op[0].argument != 1) return false;
    if (op[1].opcode != TA_OP_I64_CONST || ta_tag_kind(op[1].bits) != TA_NATIVE) return false;
    if (op[2].opcode != TA_OP_I64_EQ) return false;
    *native_id = (uint32_t)op[1].bits;
    scan->position += 3;
    return true;
}

/* Verifies that table slot 1 is the plain native entry (ta_driver_native_entry or the
 * new.target == undefined branch of ta_driver_native_construct_entry) calling
 * TA_INTRINSIC_CALL_NATIVE_FRAME directly with the dispatch's operand layout. */
static bool ta_plain_native_entry(const ta_tinyscript_module *module, const ta_instruction *call, uint32_t arity)
{
    const ta_funcref_table *table = &module->tables[call->table_index];
    if (table->length <= 1 || !table->slots[1]) return false;
    uint32_t entry = table->slots[1] - 1;
    if (entry < module->import_count || entry >= module->function_count) return false;
    const ta_prepared_function *fn = &module->functions[entry];
    const ta_instruction *op = fn->instructions;
    if (!op || fn->count < arity + 5) return false;
    uint32_t at = 0;
    bool construct_branch = false;
    if (fn->count > arity + 5) {
        if (op[0].opcode != TA_OP_LOCAL_GET || op[0].argument != arity + 2) return false;
        if (op[1].opcode != TA_OP_I64_CONST || op[1].bits != ta_tag_prefix(TA_VOID)) return false;
        if (op[2].opcode != TA_OP_I64_EQ || op[3].opcode != TA_OP_IF) return false;
        at = 4;
        construct_branch = true;
    }
    if (at + arity + 5 > fn->count) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 0) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 1) return false;
    for (uint32_t k = 0; k < arity; ++k)
        if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1 + k) return false;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 3) return false;
    if (op[at].opcode != TA_OP_CALL || op[at].argument >= module->import_count ||
        module->imports[op[at].argument] != TA_INTRINSIC_CALL_NATIVE_FRAME ||
        module->functions[op[at].argument].type->count != arity + 3)
        return false;
    ++at;
    if (!construct_branch) return op[at].opcode == TA_OP_END && at + 1 == fn->count;
    if (op[at].opcode != TA_OP_ELSE) return false;
    uint32_t after_if = op[at].target;
    return after_if < fn->count && op[after_if].opcode == TA_OP_END && after_if + 1 == fn->count;
}

/* The dispatch's indirect call when the dispatch ends with the plain ta_driver_dispatch_body
 * sequence, optionally preceded by top-level native-only search-protocol guards
 * (`if (callee == TA_NATIVE_X [|| callee == TA_NATIVE_Y]) { ... }`). Guest callees and any
 * non-guarded TA_NATIVE callee can then bypass the dispatch frame directly. NULL for any other
 * body (a linked image's table-less form, or an unrecognized hook). */
static const ta_instruction *ta_plain_dispatch(ta_tinyscript_module *module)
{
    const ta_prepared_function *fn = &module->functions[module->dispatch - 1];
    const ta_instruction *op = fn->instructions;
    uint32_t arity = fn->type->count - 3;
    if (!op || fn->count < arity + 8) return NULL;
    uint32_t tail = fn->count - (arity + 8);
    ta_dispatch_scan scan = {op, 0, tail};
    module->dispatch_hook_count = 0;
    while (scan.position < tail) {
        uint32_t first_native = 0, second_native = 0;
        bool has_second = false;
        if (!ta_match_native_guard(&scan, &first_native)) return NULL;
        if (scan.limit - scan.position >= 4 && op[scan.position].opcode == TA_OP_LOCAL_GET &&
            ta_match_native_guard(&scan, &second_native)) {
            if (scan.position >= tail || op[scan.position++].opcode != TA_OP_I32_OR) return NULL;
            has_second = true;
        }
        if (scan.position >= tail || op[scan.position].opcode != TA_OP_IF) return NULL;
        uint32_t next = op[scan.position].target;
        if (next <= scan.position + 1 || next > tail || op[next - 1].opcode != TA_OP_END) return NULL;
        if (module->dispatch_hook_count + (has_second ? 2u : 1u) >
            sizeof module->dispatch_hook_natives / sizeof module->dispatch_hook_natives[0])
            return NULL;
        module->dispatch_hook_natives[module->dispatch_hook_count++] = first_native;
        if (has_second) module->dispatch_hook_natives[module->dispatch_hook_count++] = second_native;
        scan.position = next;
    }
    uint32_t at = tail;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 0) return NULL;
    for (uint32_t k = 0; k < arity; ++k)
        if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 2 + k) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1) return NULL;
    if (op[at].opcode != TA_OP_I64_CONST || op[at++].bits != ta_tag_prefix(TA_VOID)) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != arity + 2) return NULL;
    if (op[at].opcode != TA_OP_LOCAL_GET || op[at++].argument != 1) return NULL;
    if (op[at].opcode != TA_OP_CALL || op[at].argument >= module->import_count ||
        module->imports[op[at++].argument] != TA_INTRINSIC_DISPATCH_SLOT) return NULL;
    const ta_instruction *call = &op[at++];
    if (call->opcode != TA_OP_CALL_INDIRECT || call->table_index >= module->table_count ||
        call->argument >= module->type_count) return NULL;
    const ta_type *expected = &module->types[call->argument];
    if (expected->count != arity + 4 || expected->result != fn->type->result) return NULL;
    if (op[at].opcode != TA_OP_END) return NULL;
    module->plain_native_dispatch = ta_plain_native_entry(module, call, arity);
    return call;
}


bool ta_finish_abi(ta_tinyscript_module *module)
{
    if (module->array_visitor) {
        uint32_t i = module->array_visitor - 1;
        if (i < module->import_count || i >= module->function_count) return false;
        const ta_type *signature = module->functions[i].type;
        const uint8_t args[] = {TA_I64, TA_I64, TA_I64, TA_BOOLEAN, TA_NUMBER, TA_BOOLEAN}; /* The wider visitor adds the last. */
        /* Version 1 is the five-parameter form, version 2 the wide form's six (d-visitor-version). */
        if (signature->result != TA_I64 || signature->count != sizeof args - 2u + module->array_visitor_version ||
            !ta_equal((ta_bytes){args, signature->count}, (ta_bytes){signature->arguments, signature->count})) return false;
    }
    if (!ta_bind_callables(module)) return false;
    module->plain_dispatch = NULL;
    module->plain_native_dispatch = false;
    module->dispatch_hook_count = 0;
    if (module->dispatch) {
        if (module->dispatch <= module->import_count || module->dispatch > module->function_count) return false;
        const ta_type *type = module->functions[module->dispatch - 1].type;
        if (type->result != TA_I64 || type->count < 3 || type->count > TA_SOURCE_PARAMETERS + 3 ||
            type->arguments[type->count - 1] != TA_BOOLEAN) return false;
        for (unsigned i = 0; i + 1 < type->count; ++i) if (type->arguments[i] != TA_I64) return false;
        module->plain_dispatch = ta_plain_dispatch(module);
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

static uint32_t ta_literal_units_hash(ta_bytes units)
{
    uint32_t hash = UINT32_C(2166136261);
    size_t i = 0;
    for (; i + 4 <= units.length; i += 4) {
        uint32_t word = (uint32_t)units.data[i] | ((uint32_t)units.data[i + 1] << 8) |
            ((uint32_t)units.data[i + 2] << 16) | ((uint32_t)units.data[i + 3] << 24);
        hash = (hash ^ word) * UINT32_C(0x9e3779b1);
    }
    for (; i < units.length; ++i) hash = (hash ^ units.data[i]) * UINT32_C(16777619);
    hash ^= hash >> 16;
    return hash;
}

typedef struct {
    uint32_t *slots;
    uint32_t mask;
    uint32_t count;
} ta_literal_index_build;

static void ta_literal_index_visit(const ta_tinyscript_module *module, ta_literal_index_build *build, uint32_t offset)
{
    ta_bytes units;
    if (offset >= module->data.length || !ta_literal_utf16_at(module->data, offset, &units)) return;
    if (units.length < 4 || units.length > 64) return;
    if (!build->slots) {
        ++build->count;
        return;
    }
    uint32_t slot = ta_literal_units_hash(units) & build->mask;
    while (build->slots[slot]) {
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, build->slots[slot] - 1, &existing) && ta_equal(existing, units)) return;
        slot = (slot + 1) & build->mask;
    }
    build->slots[slot] = offset + 1;
    ++build->count;
}

static bool ta_intrinsic_has_name_const(unsigned intrinsic)
{
    return intrinsic == TA_INTRINSIC_VALUE_READ_FIELD || intrinsic == TA_INTRINSIC_OBJECT_READ_FIELD ||
        intrinsic == TA_INTRINSIC_SHAPE_READ || intrinsic == TA_INTRINSIC_SHAPE_WRITE ||
        intrinsic == TA_INTRINSIC_STRING_EQUAL || intrinsic == TA_INTRINSIC_OBJECT_FROM_FIELD;
}

static void ta_literal_index_scan(const ta_tinyscript_module *module, ta_literal_index_build *build)
{
    for (uint32_t i = 0; i < module->layout_count; ++i) {
        const ta_record_shape *shape = module->literal_layouts[i];
        for (uint32_t k = 0; k < shape->count; ++k)
            if (shape->keys[k].type == TA_STRING && shape->keys[k].value >= 0)
                ta_literal_index_visit(module, build, (uint32_t)shape->keys[k].value);
    }
    for (uint32_t f = module->import_count; f < module->function_count; ++f) {
        const ta_prepared_function *fn = &module->functions[f];
        /* Register code names its literals in its constants: a string's reference, or a name's
         * offset as a number. */
        for (uint32_t k = 0; fn->bc && k < fn->constant_count + fn->pool_count; ++k) {
            ta_binary64 constant = {.number = k < fn->constant_count ? fn->constants[k] : fn->pool[k - fn->constant_count]};
            if (ta_tag_kind(constant.bits) == TA_STRING && (int32_t)constant.bits >= 0)
                ta_literal_index_visit(module, build, (uint32_t)(int32_t)constant.bits);
            else if (constant.number >= 0 && constant.number < (double)module->data.length &&
                     constant.number == (double)(uint32_t)constant.number)
                ta_literal_index_visit(module, build, (uint32_t)constant.number);
        }
        for (uint32_t j = 0; j < fn->count; ++j) {
            const ta_instruction *op = &fn->instructions[j];
            if (op->opcode == TA_OP_I64_CONST && ta_tag_kind(op->bits) == TA_STRING) {
                int32_t ref = (int32_t)op->bits;
                if (ref >= 0) ta_literal_index_visit(module, build, (uint32_t)ref);
            } else if (op->opcode == TA_OP_CALL && op->argument < module->import_count &&
                       ta_intrinsic_has_name_const(module->imports[op->argument])) {
                uint32_t lookback = j < 3 ? j : 3;
                for (uint32_t d = 1; d <= lookback; ++d) {
                    const ta_instruction *prev = &fn->instructions[j - d];
                    if (prev->opcode == TA_OP_I32_CONST && prev->number >= 0 && prev->number < (double)module->data.length)
                        ta_literal_index_visit(module, build, (uint32_t)(int32_t)prev->number);
                }
            }
        }
    }
}

void ta_prepare_literal_index(ta_tinyscript_module *module, ta_arena *arena)
{
    module->length_offset = -1;
    if (!module->explicit_abi || module->data.length < 4) return;
    ta_literal_index_build count_pass = {0};
    ta_literal_index_scan(module, &count_pass);
    if (!count_pass.count) return;
    uint32_t capacity = 64;
    while (capacity < count_pass.count * 2 && capacity <= UINT32_MAX / 2) capacity *= 2;
    if (capacity > (arena->capacity - arena->used) / sizeof(uint32_t)) return;
    uint32_t *index = ta_allocate(arena, (size_t)capacity * sizeof *index, _Alignof(uint32_t));
    if (!index) return;
    ta_zero(index, (size_t)capacity * sizeof *index);
    ta_literal_index_build fill_pass = {.slots = index, .mask = capacity - 1};
    ta_literal_index_scan(module, &fill_pass);
    module->literal_index = index;
    module->literal_mask = capacity - 1;
    static const uint8_t length_units[12] = {'l', 0, 'e', 0, 'n', 0, 'g', 0, 't', 0, 'h', 0};
    uint32_t slot = ta_literal_units_hash((ta_bytes){length_units, sizeof length_units}) & module->literal_mask;
    while (index[slot]) {
        uint32_t at = index[slot] - 1;
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, at, &existing) &&
            ta_equal(existing, (ta_bytes){length_units, sizeof length_units})) {
            module->length_offset = (int32_t)at;
            break;
        }
        slot = (slot + 1) & module->literal_mask;
    }
}

bool ta_module_literal_find(const ta_tinyscript_executor *state, ta_bytes units, uint32_t *offset)
{
    const ta_tinyscript_module *module = state->module;
    if (!module->literal_index) return false;
    uint32_t mask = module->literal_mask;
    uint32_t slot = ta_literal_units_hash(units) & mask;
    while (module->literal_index[slot]) {
        uint32_t at = module->literal_index[slot] - 1;
        ta_bytes existing;
        if (ta_literal_utf16_at(module->data, at, &existing) && ta_equal(existing, units)) {
            *offset = at;
            return true;
        }
        slot = (slot + 1) & mask;
    }
    return false;
}

/* Prepare each descriptor once. It borrows the same immutable UTF-16 bytes
 * as the rest of the module and is shared by all instances and realms.
 * The high identity bit separates image layouts from managed layout handles. */
bool ta_prepare_layouts(ta_tinyscript_module *module, ta_arena *arena)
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
            key.hash = ta_key_hash_compute(&key);
            if (ta_shape_find(shape, &key) < shape->count) return false;
            shape->keys[shape->count++] = key;
        }
    }
    return !input.failed && input.position == input.bytes.length;
}

ta_bytes ta_module_data(const ta_tinyscript_executor *state)
{
    return state->module->data;
}

bool ta_module_regexp(const ta_tinyscript_executor *state, uint32_t index, ta_bytes *program)
{
    const ta_tinyscript_module *module = state->module;
    if (index >= module->regexp_count) return false;
    *program = (ta_bytes){module->regexp_records.data + module->regexp_offsets[2 * index], module->regexp_offsets[2 * index + 1]};
    return true;
}

uint32_t *ta_regexp_workspace(ta_tinyscript_executor *state, uint32_t *words)
{
    *words = TA_REGEXP_WORDS - TA_NATIVE_JOURNAL_WORDS; /* The journal keeps the last words. */
    return state->regexp_words;
}

uint32_t *ta_regexp_grow_stack(ta_tinyscript_executor *state, ta_bytes used, uint32_t *words)
{
    if (*words > UINT32_MAX / 2) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    uint32_t needed = *words * 2;
    bool moving = used.data == (const uint8_t *)state->regexp_stack;
    if (moving || state->regexp_stack_words < needed) {
        uint32_t *grown = state->allocator.allocate ?
            state->allocator.allocate(state->allocator.context, needed * sizeof *grown, _Alignof(uint32_t)) : NULL;
        if (!grown) {
            ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            return NULL;
        }
        ta_copy(grown, used.data, used.length);
        if (state->regexp_stack)
            state->allocator.release(state->allocator.context, state->regexp_stack, state->regexp_stack_words * sizeof *grown);
        state->regexp_stack = grown;
        state->regexp_stack_words = needed;
    } else ta_copy(state->regexp_stack, used.data, used.length);
    *words = state->regexp_stack_words;
    return state->regexp_stack;
}

ta_native_journal *ta_native_journal_of(ta_tinyscript_executor *state)
{
    return &state->native.journal;
}

ta_guest_function ta_function_info(const ta_tinyscript_executor *state, ta_binary64 function)
{
    ta_guest_function info = {0};
    if (ta_tag_kind(function.bits) != TA_FUNCTION) return info;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(function));
    if (!slot) {
        ta_linked_function(state, function, &info);
        return info;
    }
    const ta_tinyscript_module *module = state->module;
    const ta_prepared_function *fn = &module->slot_functions[module->tables[0].slots[slot] - 1];
    return (ta_guest_function){fn->callable_kind, fn->source_arity, fn->name_offset,
        module->source_text ? module->source_text[slot] : (ta_bytes){0}, fn->argument_reach};
}
