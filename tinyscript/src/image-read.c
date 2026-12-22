/* Bounded image fields and shared Tinyscript metadata records. */
#include "runtime.h"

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

bool ta_custom_section(ta_input *section, ta_tinyscript_module *module)
{
    ta_bytes name = ta_read_name(section);
    if (ta_equal(name, ta_text("tinyscript.engine"))) {
        if (module->engine_image || module->native_image || module->function_count || module->bc_records.data ||
            module->bc_position_records.data || ta_byte(section) != 1) return false;
        uint8_t bypass = ta_byte(section), native = ta_byte(section);
        uint32_t hooks = ta_unsigned(section);
        if (bypass > 1 || native > bypass || hooks > 4 || (!bypass && hooks)) return false;
        module->engine_image = true;
        module->dispatch_policy = (ta_instruction){.opcode = bypass ? TA_OP_CALL_INDIRECT : 0, .argument = 0, .table_index = 0};
        module->plain_native_dispatch = native != 0;
        module->dispatch_hook_count = (uint8_t)hooks;
        for (uint32_t i = 0; i < hooks; ++i) {
            uint32_t hook = ta_unsigned(section);
            if (!hook || hook >= TA_NATIVE_COUNT) return false;
            for (uint32_t k = 0; k < i; ++k) if (module->dispatch_hook_natives[k] == hook) return false;
            module->dispatch_hook_natives[i] = hook;
        }
        return !section->failed && section->position == section->bytes.length;
    }
    if (module->engine_image && ta_equal(name, ta_text("tinyscript.data"))) {
        if (module->data.data || ta_byte(section) != 1) return false;
        uint8_t exported = ta_byte(section);
        if (exported > 1) return false;
        module->memory_exported = exported != 0;
        module->data = ta_slice(section, section->bytes.length - section->position);
        return !section->failed;
    }
    if (module->engine_image && (ta_equal(name, ta_text("tinyscript.shadow")) ||
        ta_equal(name, ta_text("tinyscript.continuations")))) return true;
    if (section->failed) return false;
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
        /* 2: each callable's argument reach follows its name, as the compiler writes it. */
        if (module->callable_records.data || module->callable_version != 2) return false;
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
        /* Register code belongs only to a native image, never an intermediate WASM container. */
        if (!module->native_image || module->bc_records.data || ta_byte(section) != 1) return false;
        module->bc_records = ta_slice(section, section->bytes.length - section->position);
        return !section->failed && module->bc_records.length != 0;
    }
    if (ta_equal(name, ta_text("tinyscript.bc-positions"))) {
        if (!module->native_image || module->bc_position_records.data || ta_byte(section) != 1) return false;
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
