/* Shared program preparation, metadata binding and disassembly. */
#include "runtime.h"
#include "regexp.h"
#include "suspend.h"

static bool ta_bind_coercion_records(ta_tinyscript_module *module)
{
    ta_input records = {module->coercion_records, 0, false};
    uint32_t count = ta_unsigned(&records);
    if (!module->dispatch || count > module->import_count) return false;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t slot = ta_unsigned(&records), target = ta_unsigned(&records);
        if (records.failed || slot >= module->import_count || target <= module->import_count || target > module->function_count)
            return false;
        ta_prepared_function *import = &ta_preparing_functions(module)[slot];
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
        ta_prepared_function *fn = &ta_preparing_functions(module)[index];
        ta_bytes signature = ta_slice(&records, 1u + fn->type->count);
        if (records.failed || fn->source_signature != NULL || fn->name.length == 0 ||
            ta_export_carriers[signature.data[0]] != fn->type->result) return false;
        for (uint32_t arg = 0; arg < fn->type->count; ++arg)
            if (ta_export_carriers[signature.data[arg + 1]] != fn->type->arguments[arg]) return false;
        fn->source_signature = signature.data;
    }
    return !records.failed && records.position == records.bytes.length;
}

static bool ta_bind_callables(ta_tinyscript_module *module)
{
    ta_input entries = {module->callable_records, 0, false};
    while (entries.position < entries.bytes.length) {
        uint32_t slot = ta_unsigned(&entries);
        uint8_t kind = ta_byte(&entries);
        uint32_t arity = ta_unsigned(&entries), offset = ta_unsigned(&entries);
        uint8_t reach = ta_byte(&entries);
        if (entries.failed || reach > TA_SOURCE_PARAMETERS + 1 || !module->table_count || slot < TA_FIRST_GUEST_SLOT ||
            slot >= module->tables[0].length || (kind < TA_JS_CALLABLE || kind > TA_JS_DERIVED) ||
            arity > TA_SOURCE_PARAMETERS || offset > module->data.length || module->data.length - offset < 4)
            return false;
        const uint8_t *p = module->data.data + offset;
        uint32_t units = p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
        uint32_t ref = module->tables[0].slots[slot];
        if (units > (module->data.length - offset - 4) / 2 || ref <= module->import_count ||
            ref > module->function_count || module->functions[ref - 1].callable_kind) return false;
        ta_prepared_function *fn = &ta_preparing_functions(module)[ref - 1];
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
    if (table->length > (arena->capacity - arena->used) / sizeof(ta_bytes)) {
        module->decoding_need = SIZE_MAX;
        return false;
    }
    module->source_text = ta_allocate(arena, table->length * sizeof(ta_bytes), _Alignof(ta_bytes));
    if (!module->source_text) {
        module->decoding_need = SIZE_MAX;
        return false;
    }
    ta_zero(ta_preparing_source_text(module), table->length * sizeof(ta_bytes));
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
            ta_preparing_source_text(module)[slot] = (ta_bytes){source.data + start, end - start};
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
    if (!ta_bind_callables(module)) return false;
    module->plain_dispatch = NULL;
    if (!module->native_image && !module->engine_image) {
        module->plain_native_dispatch = false;
        module->dispatch_hook_count = 0;
    }
    if (module->dispatch) {
        if (module->dispatch <= module->import_count || module->dispatch > module->function_count) return false;
        const ta_type *type = module->functions[module->dispatch - 1].type;
        if (type->result != TA_I64 || type->count < 3 || type->count > TA_SOURCE_PARAMETERS + 3 ||
            type->arguments[type->count - 1] != TA_BOOLEAN) return false;
        for (unsigned i = 0; i + 1 < type->count; ++i) if (type->arguments[i] != TA_I64) return false;
        if (module->engine_image && module->dispatch_policy.opcode == TA_OP_CALL_INDIRECT) {
            if (!module->table_count || !module->type_count || module->tables[0].length < 2) return false;
            const ta_type *generic = &module->types[0];
            if (generic->result != TA_I64 || generic->count != type->count + 1u ||
                generic->arguments[generic->count - 1u] != TA_BOOLEAN) return false;
            for (uint32_t k = 0; k + 1u < generic->count; ++k)
                if (generic->arguments[k] != TA_I64) return false;
            if (module->plain_native_dispatch) {
                uint32_t reference = module->tables[0].slots[1];
                if (reference <= module->import_count || reference > module->function_count) return false;
                const ta_type *native = module->functions[reference - 1u].type;
                if (native->result != generic->result || !ta_equal((ta_bytes){native->arguments, native->count},
                    (ta_bytes){generic->arguments, generic->count})) return false;
            }
            module->plain_dispatch = &module->dispatch_policy;
        } else if (!module->native_image && !module->engine_image) module->plain_dispatch = ta_plain_dispatch(module);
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
    const ta_tinyscript_module *module = state->session.program;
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
    if (input.failed || !total || total > (input.bytes.length - input.position) / 2 || total > INT32_MAX) return false;
    if (total > (arena->capacity - arena->used) / sizeof *module->literal_layouts) {
        module->decoding_need = SIZE_MAX;
        return false;
    }
    const ta_record_shape **layouts = ta_allocate(arena, total * sizeof *layouts, _Alignof(const ta_record_shape *));
    if (!layouts) {
        module->decoding_need = SIZE_MAX;
        return false;
    }
    module->literal_layouts = layouts;
    module->layout_count = total;
    while (total) {
        uint32_t count = ta_unsigned(&input);
        if (!count || count > TA_LITERAL_FIELDS) return false;
        size_t bytes = sizeof(ta_record_shape) + count * sizeof(ta_key);
        ta_record_shape *shape = ta_allocate(arena, bytes, _Alignof(ta_record_shape));
        if (!shape) {
            module->decoding_need = SIZE_MAX;
            return false;
        }
        *shape = (ta_record_shape){.identity = TA_LITERAL_LAYOUT_FLAG | --total};
        layouts[total] = shape;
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
    return state->session.program->data;
}

bool ta_module_regexp(const ta_tinyscript_executor *state, uint32_t index, ta_bytes *program)
{
    const ta_tinyscript_module *module = state->session.program;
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
    const ta_tinyscript_module *module = state->session.program;
    const ta_prepared_function *fn = &module->slot_functions[module->tables[0].slots[slot] - 1];
    return (ta_guest_function){fn->callable_kind, fn->source_arity, fn->name_offset,
        module->source_text ? module->source_text[slot] : (ta_bytes){0}, fn->argument_reach};
}

/* Why the image was refused: a section this runtime does not know, named, in the workspace. */
static const char *ta_refusal(const ta_tinyscript_module *module, ta_arena *arena)
{
    static const char generic[] = "invalid or unsupported program image";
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
    bool native = request->image.length >= 4 && request->image.data[0] == 'T' && request->image.data[1] == 'S' &&
        request->image.data[2] == 'B' && request->image.data[3] == 0;
    if (!(native ? ta_decode_native(&image, module, &arena) : ta_decode_wasm(&image, module, &arena))) {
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
    /* Native functions run only their register code. WebAssembly bodies were either decoded for
     * inspection by ta_decode_wasm or left to an external engine; neither has a fallback here. */
    for (uint32_t i = module->import_count; module->native_image && i < module->function_count; ++i) {
        if (module->functions[i].bc) continue;
        result->diagnostic = (ta_tinyscript_diagnostic){"native image is missing a function's bytecode", 0, 0, {0}};
        return TA_TINYSCRIPT_INVALID;
    }
    ta_prepare_literal_index(module, &arena);
    for (uint32_t i = module->import_count; i < module->function_count; ++i) {
        ta_prepared_function *fn = &ta_preparing_functions(module)[i];
        if (fn->bc != NULL) continue;
        fn->root_count = fn->local_count;
        fn->frame_width = fn->local_count;
        if (module->engine_image && fn->frame_width < TA_SUSPEND_HEADER)
            fn->root_count = fn->frame_width = TA_SUSPEND_HEADER;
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

#include "bc-names.inc"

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
