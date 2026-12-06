#include "internal.h"
#include "instructions.inc"

static void ta_name(ta_writer *writer, ta_bytes name)
{
    ta_write_unsigned(writer, (uint32_t)name.length);
    ta_write(writer, name);
}

static void ta_section(ta_writer *writer, uint8_t section, ta_writer *body)
{
    if (body->failed) {
        writer->failed = true;
        return;
    }
    ta_write_byte(writer, section);
    ta_write_unsigned(writer, (uint32_t)body->output->length);
    ta_write(writer, (ta_bytes){body->output->data, body->output->length});
    body->output->length = 0;
}

static void ta_type(ta_writer *writer, ta_bytes arguments, uint8_t result)
{
    ta_write_byte(writer, 0x60);
    ta_write_unsigned(writer, (uint32_t)arguments.length);
    for (size_t index = 0; index < arguments.length; ++index)
        ta_write_byte(writer, ta_wasm_type(arguments.data[index]));
    ta_write_byte(writer, result == TA_VOID ? 0 : 1);
    if (result != TA_VOID) ta_write_byte(writer, ta_wasm_type(result));
}

typedef struct {
    uint16_t signatures[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS];
    uint16_t slots[TA_ALL_SIGNATURES + TA_LITERAL_FIELDS];
    uint32_t count;
} ta_import_types;

/* Each literal arity has a distinct WASM type but all import the same
 * Tinyscript operation. The descriptor and guest value lanes are typed. */
static unsigned ta_import_signature(unsigned entry)
{
    return entry < TA_ALL_INTRINSICS ? ta_intrinsics[entry].type : TA_ALL_SIGNATURES + entry - TA_ALL_INTRINSICS;
}

static void ta_types(ta_writer *writer, const ta_image *image, ta_import_types *types)
{
    for (uint32_t index = 0; index < image->import_count; ++index) {
        unsigned signature = ta_import_signature(image->imports[index]);
        if (types->slots[signature] != 0) continue;
        types->signatures[types->count++] = (uint16_t)signature;
        types->slots[signature] = (uint16_t)types->count;
    }
    ta_write_unsigned(writer, image->count + types->count + (image->table_count != 0) + image->exception_tag);
    uint8_t frame[TA_MAX_PARAMETERS];
    for (uint32_t i = 0; i < image->call_arity; ++i) frame[i] = TA_DYNAMIC;
    if (image->table_count) {
        frame[image->call_arity] = TA_BOOLEAN; /* Guest frame has a new.target lane. */
        ta_type(writer, (ta_bytes){frame, image->call_arity + 1}, TA_DYNAMIC);
    }
    for (uint32_t index = 0; index < types->count; ++index) {
        unsigned signature = types->signatures[index];
        if (signature >= TA_ALL_SIGNATURES) {
            uint8_t params[TA_LITERAL_FIELDS + 1] = {TA_BOOLEAN};
            unsigned count = 2 + signature - TA_ALL_SIGNATURES;
            for (unsigned i = 1; i < count; ++i) params[i] = TA_DYNAMIC;
            ta_type(writer, (ta_bytes){params, count}, TA_BOOLEAN);
            continue;
        }
        if (ta_signatures[signature].frame) {
            uint32_t count = image->call_arity + (ta_signatures[signature].count - 3);
            frame[count - 1] = TA_BOOLEAN;
            ta_type(writer, (ta_bytes){frame, count}, TA_DYNAMIC);
            frame[count - 1] = TA_DYNAMIC;
            continue;
        }
        ta_type(writer, (ta_bytes){ta_signatures[signature].arguments, ta_signatures[signature].count},
                ta_signatures[signature].result);
    }
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        ta_type(writer, (ta_bytes){function->parameter_types, function->parameter_count}, function->result_type);
    }
    if (image->exception_tag) {
        const uint8_t payload = TA_DYNAMIC;
        ta_type(writer, (ta_bytes){&payload, 1}, TA_VOID);
    }
}

static bool ta_host_abi(const ta_image *image)
{
    return image->target == TA_TINYSCRIPT_TARGET_WASM_HOST;
}

/* An import whose WASM type follows the image (a frame's lanes follow its call arity, a literal's its
 * field count) takes, for an external host, its parameter count after a slash: the runtime exports
 * one function per count, as an engine links an import to an export of exactly its type. */
static uint32_t ta_import_width(const ta_image *image, unsigned entry)
{
    unsigned signature = ta_import_signature(entry);
    if (signature >= TA_ALL_SIGNATURES) return 2 + signature - TA_ALL_SIGNATURES;
    if (ta_signatures[signature].frame) return image->call_arity + (ta_signatures[signature].count - 3u);
    return 0;
}

static void ta_imports(ta_writer *writer, const ta_image *image, const ta_import_types *types)
{
    uint32_t count = image->import_count;
    bool host = ta_host_abi(image);
    ta_write_unsigned(writer, count + (host ? 1u + image->exception_tag : 0u));
    for (uint32_t index = 0; index < count; ++index) {
        unsigned entry = image->imports[index];
        unsigned intrinsic = entry < TA_ALL_INTRINSICS ? entry : TA_INTRINSIC_SHAPE_LITERAL;
        ta_bytes name = ta_text(ta_intrinsics[intrinsic].name);
        uint32_t width = host ? ta_import_width(image, entry) : 0;
        ta_name(writer, ta_text("tinyscript"));
        if (width == 0) {
            ta_name(writer, name);
        } else {
            uint32_t digits = width < 10 ? 1u : width < 100 ? 2u : 3u;
            ta_write_unsigned(writer, (uint32_t)name.length + 1u + digits);
            ta_write(writer, name);
            ta_write_byte(writer, '/');
            ta_write_decimal(writer, width);
        }
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, types->slots[ta_import_signature(entry)] - 1u + (image->table_count != 0));
    }
    if (!host) return;
    /* The runtime's memory, unbounded, and its exception tag, which a guest throw and the runtime's
     * thrown errors share. */
    ta_name(writer, ta_text("tinyscript"));
    ta_name(writer, ta_text("memory"));
    ta_write_byte(writer, 2);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, 0);
    if (!image->exception_tag) return;
    ta_name(writer, ta_text("tinyscript"));
    ta_name(writer, ta_text("exception"));
    ta_write_byte(writer, 4);
    ta_write_byte(writer, 0);
    ta_write_unsigned(writer, image->count + types->count + (image->table_count != 0));
}

static bool ta_visible_export(const ta_image *image, const ta_function *fn)
{
    return fn->exported && (fn->script || fn->source == image->entry_source);
}

static void ta_exports(ta_writer *writer, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t index = 0; index < image->count; ++index)
        if (ta_visible_export(image, &image->functions[index]))
            ++count;
    if (ta_host_abi(image)) {
        ta_write_unsigned(writer, count);
    } else {
        ta_write_unsigned(writer, count + image->export_memory + image->exception_tag);
    }
    if (image->exception_tag && !ta_host_abi(image)) {
        ta_name(writer, ta_text("tinyscript.exception"));
        ta_write_byte(writer, 4);
        ta_write_byte(writer, 0);
    }
    if (image->export_memory && !ta_host_abi(image)) {
        ta_name(writer, ta_text("memory"));
        ta_write_byte(writer, 2);
        ta_write_byte(writer, 0);
    }
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        if (!ta_visible_export(image, function)) continue;
        ta_name(writer, function->name);
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, image->import_count + index);
    }
}

static void ta_locals(ta_writer *writer, const ta_function *function)
{
    ta_write_unsigned(writer, function->local_count);
    for (uint32_t index = 0; index < function->local_count; ++index) {
        ta_write_byte(writer, 1);
        ta_write_byte(writer, ta_wasm_type(ta_local_type(function, index)));
    }
}

static void ta_bodies(ta_writer *writer, const ta_image *image)
{
    uint8_t local_bytes[TA_MAX_LOCALS * 2 + 5];
    ta_buffer local_output = {local_bytes, sizeof local_bytes, 0};
    ta_writer locals = {&local_output, false};
    ta_write_unsigned(writer, image->count);
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        ta_locals(&locals, function);
        ta_write_unsigned(writer, (uint32_t)(local_output.length + function->code.length));
        ta_write(writer, (ta_bytes){local_bytes, local_output.length});
        ta_write(writer, function->code);
        local_output.length = 0;
    }
}

static void ta_names(ta_writer *writer, const ta_image *image, ta_buffer *scratch)
{
    ta_name(writer, ta_text("name"));
    size_t start = writer->output->length;
    ta_writer names = {scratch, false};
    ta_write_unsigned(&names, image->count);
    for (uint32_t index = 0; index < image->count; ++index) {
        ta_write_unsigned(&names, image->import_count + index);
        ta_name(&names, image->functions[index].name);
    }
    if (!names.failed) {
        ta_write_byte(writer, 1);
        ta_write_unsigned(writer, (uint32_t)scratch->length);
        ta_write(writer, (ta_bytes){scratch->data, scratch->length});
    } else {
        writer->failed = true;
    }
    if (writer->failed) writer->output->length = start;
}

static bool ta_has_managed_abi(const ta_function *function)
{
    if (ta_wasm_type(function->result_type) != function->result_type) return true;
    for (uint32_t i = 0; i < function->parameter_count; ++i)
        if (ta_wasm_type(function->parameter_types[i]) != function->parameter_types[i]) return true;
    return false;
}

static void ta_export_abi(ta_writer *body, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t i = 0; i < image->count; ++i) {
        const ta_function *fn = &image->functions[i];
        if (ta_visible_export(image, fn) && ta_has_managed_abi(fn)) ++count;
    }
    ta_name(body, ta_text("tinyscript.abi"));
    ta_write_byte(body, count == 0 ? 1 : 2);
    ta_write_byte(body, image->input_memory ? 1 : 0);
    if (count == 0) return;
    ta_write_unsigned(body, count);
    for (uint32_t i = 0; i < image->count; ++i) {
        const ta_function *fn = &image->functions[i];
        if (!ta_visible_export(image, fn) || !ta_has_managed_abi(fn)) continue;
        ta_write_unsigned(body, image->import_count + i);
        ta_write_byte(body, fn->result_type);
        ta_write(body, (ta_bytes){fn->parameter_types, fn->parameter_count});
    }
}

/* Whether a function of this source keeps its text: the program's own sources do, debug or not, so
 * Function.prototype.toString gives a function's source text (d-tostring-sources); the library's
 * (tinyscript:promise.js, tinyscript:host.ts, ...) do not, and their functions print as built-ins. */
static bool ta_kept_source(const ta_image *image, uint32_t source)
{
    ta_bytes name = image->sources[source].name;
    ta_bytes prefix = ta_text("tinyscript:");
    return !(name.length >= prefix.length && ta_equal((ta_bytes){name.data, prefix.length}, prefix));
}

/* Group ranges by source. An arrow nested inside a class method reuses the
 * same source bytes as the method and class. */
static void ta_debug_sources(ta_writer *module, ta_writer *body, const ta_image *image)
{
    if (image->table_count <= TA_FIRST_GUEST_SLOT) return;
    ta_name(body, ta_text("tinyscript.sources"));
    ta_write_byte(body, 1);
    for (uint32_t source = 0; source < image->source_count; ++source) {
        if (!ta_kept_source(image, source)) continue;
        uint32_t count = 0;
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (ref && image->functions[ref - 1].source == source && image->functions[ref - 1].text_end) ++count;
        }
        if (!count) continue;
        ta_name(body, image->sources[source].text);
        ta_write_unsigned(body, count);
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (!ref) continue;
            const ta_function *fn = &image->functions[ref - 1];
            if (fn->source != source || !fn->text_end) continue;
            ta_write_unsigned(body, slot);
            ta_write_unsigned(body, fn->text_start);
            ta_write_unsigned(body, fn->text_end);
        }
    }
    ta_section(module, 0, body);
}

bool ta_emit(const ta_image *image, ta_buffer *output, ta_arena *arena)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    size_t available = (arena->capacity - arena->used) / (image->debug ? 2u : 1u);
    size_t capacity = available < output->capacity ? available : output->capacity;
    uint8_t *storage = ta_allocate(arena, capacity, 1);
    if (storage == NULL) return false;
    ta_buffer section = {storage, capacity, 0};
    ta_writer body = {&section, false};
    ta_writer module = {output, false};
    ta_write(&module, (ta_bytes){header, sizeof header});
    ta_export_abi(&body, image);
    ta_section(&module, 0, &body);
    if (image->array_visitor) {
        ta_name(&body, ta_text("tinyscript.array-visitor"));
        ta_write_byte(&body, image->wide_visitor ? 2 : 1);
        ta_write_unsigned(&body, image->import_count + image->array_visitor - 1);
        ta_section(&module, 0, &body);
    }
    if (image->dispatch) {
        ta_name(&body, ta_text("tinyscript.dispatch"));
        ta_write_byte(&body, 4);
        ta_write_unsigned(&body, image->dispatch);
        ta_write_unsigned(&body, image->definition_driver);
        ta_write_unsigned(&body, image->own_value_driver);
        ta_write_unsigned(&body, image->iterable_driver);
        ta_section(&module, 0, &body);
    }
    unsigned adapters = 0;
    for (unsigned i = 0; i < image->import_count; ++i)
        if (image->coercions && image->imports[i] < TA_ALL_INTRINSICS && image->coercions[image->imports[i]]) ++adapters;
    if (adapters) {
        ta_name(&body, ta_text("tinyscript.coercion"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, adapters);
        for (unsigned i = 0; i < image->import_count; ++i) {
            if (image->imports[i] >= TA_ALL_INTRINSICS) continue;
            unsigned adapter = image->coercions[image->imports[i]];
            if (!adapter) continue;
            ta_write_unsigned(&body, i);
            ta_write_unsigned(&body, image->import_count + adapter);
        }
        ta_section(&module, 0, &body);
    }
    if (image->table_count > TA_FIRST_GUEST_SLOT) {
        ta_name(&body, ta_text("tinyscript.functions"));
        ta_write_byte(&body, 2); /* 2: each callable's argument reach follows its name. */
        for (uint32_t slot = TA_FIRST_GUEST_SLOT; slot < image->table_count; ++slot) {
            uint32_t ref = image->table_functions[slot];
            if (!ref) continue;
            const ta_function *fn = &image->functions[ref - 1];
            ta_write_unsigned(&body, slot);
            ta_write_byte(&body, fn->callable_kind);
            ta_write_unsigned(&body, fn->source_arity);
            ta_write_unsigned(&body, fn->name_offset - image->literal_base);
            ta_write_byte(&body, fn->argument_reach);
        }
        ta_section(&module, 0, &body);
    }
    if (image->families != TA_FAMILY_ALL) { /* d-intrinsic-families: the families the program can reach. */
        ta_name(&body, ta_text("tinyscript.intrinsics"));
        ta_write_byte(&body, TA_FAMILIES_VERSION);
        ta_write_unsigned(&body, image->families);
        ta_section(&module, 0, &body);
    }
    if (image->regexps.length) {
        ta_name(&body, ta_text("tinyscript.regexp"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->regexps);
        ta_section(&module, 0, &body);
    }
    if (image->session_variable_count) { /* d-eval-session-variables: what code compiled at run time binds. */
        ta_name(&body, ta_text("tinyscript.session-variables"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, image->session_variable_count);
        for (uint32_t i = 0; i < image->session_variable_count; ++i) {
            const ta_tinyscript_session_variable *variable = &image->session_variables[i];
            ta_name(&body, (ta_bytes){variable->name.data, variable->name.length});
            ta_write_unsigned(&body, variable->slot);
            ta_write_byte(&body, variable->read_only ? 1 : 0);
        }
        ta_section(&module, 0, &body);
    }
    if (image->namespaces.length) {
        ta_name(&body, ta_text("tinyscript.namespace"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->namespaces);
        ta_section(&module, 0, &body);
    }
    ta_import_types types = {0};
    ta_types(&body, image, &types);
    ta_section(&module, 1, &body);
    if (image->import_count != 0 || ta_host_abi(image)) {
        ta_imports(&body, image, &types);
        ta_section(&module, 2, &body);
    }
    ta_write_unsigned(&body, image->count);
    for (uint32_t index = 0; index < image->count; ++index)
        ta_write_unsigned(&body, index + types.count + (image->table_count != 0));
    ta_section(&module, 3, &body);
    if (image->table_count) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0x70); /* funcref */
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->table_count);
        ta_section(&module, 4, &body);
    }
    if ((image->export_memory || image->data.length != 0) && !ta_host_abi(image)) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->input_memory ? 2u :
                          (uint32_t)((image->data.length + TA_PAGE_BYTES - 1) / TA_PAGE_BYTES));
        ta_section(&module, 5, &body);
    }
    if (image->exception_tag && !ta_host_abi(image)) {
        ta_write_byte(&body, 1);
        ta_write_byte(&body, 0);
        ta_write_unsigned(&body, image->count + types.count + (image->table_count != 0));
        ta_section(&module, 13, &body);
    }
    if (image->binding_count) {
        ta_write_unsigned(&body, image->binding_count + image->flag_count);
        for (const ta_module_binding *b = image->bindings; b; b = b->next) {
            uint8_t lane = ta_wasm_type(b->type);
            ta_write_byte(&body, lane);
            ta_write_byte(&body, image->start_function || b->writable);
            uint64_t bits = image->start_function ? (b->type == TA_DYNAMIC ? ta_tag_prefix(TA_VOID) : 0) : b->bits;
            if (lane == TA_I64) {
                ta_write_byte(&body, TA_OP_I64_CONST);
                ta_write_signed64(&body, bits);
            } else if (lane == TA_NUMBER) {
                ta_write_byte(&body, TA_OP_F64_CONST);
                ta_write_double(&body, (ta_binary64){.bits = bits}.number);
            } else {
                ta_write_byte(&body, TA_OP_I32_CONST);
                ta_write_signed(&body, (int32_t)bits);
            }
            ta_write_byte(&body, TA_OP_END);
        }
        for (uint32_t i = 0; i < image->flag_count; ++i) {
            static const uint8_t unset[] = {TA_BOOLEAN, 1, TA_OP_I32_CONST, 0, TA_OP_END};
            ta_write(&body, (ta_bytes){unset, sizeof unset});
        }
        ta_section(&module, 6, &body);
    }
    ta_exports(&body, image);
    ta_section(&module, 7, &body);
    if (image->start_function) {
        ta_write_unsigned(&body, image->start_function - 1 + image->import_count);
        ta_section(&module, 8, &body);
    }
    if (image->table_count) {
        uint32_t live = 0;
        for (uint32_t i = 0; i < image->table_count; ++i)
            if (image->table_functions[i]) ++live;
        ta_write_unsigned(&body, live);
        for (uint32_t i = 0; i < image->table_count; ++i) {
            if (!image->table_functions[i]) continue;
            ta_write_byte(&body, 0); /* Active index segment in the default table. */
            ta_write_byte(&body, TA_OP_I32_CONST);
            ta_write_signed(&body, (int32_t)i);
            ta_write_byte(&body, TA_OP_END);
            ta_write_byte(&body, 1);
            ta_write_unsigned(&body, image->import_count + image->table_functions[i] - 1);
        }
        ta_section(&module, 9, &body);
    }
    ta_bodies(&body, image);
    ta_section(&module, 10, &body);
    if ((image->data.length != 0 || image->export_memory) && ta_host_abi(image)) {
        /* The literals stay with the image for the runtime, which reads them from its prepared copy;
         * the shared memory's addresses are the runtime's (ta_wasm_host_image). */
        ta_name(&body, ta_text("tinyscript.data"));
        ta_write_byte(&body, 1);
        ta_write_byte(&body, image->export_memory ? 1 : 0);
        ta_write(&body, image->data);
        ta_section(&module, 0, &body);
    } else if (image->data.length != 0) {
        static const uint8_t data_header[] = {1, 0, 0x41, 0, 0x0b};
        ta_write(&body, (ta_bytes){data_header, sizeof data_header});
        ta_write_unsigned(&body, (uint32_t)image->data.length);
        ta_write(&body, image->data);
        ta_section(&module, 11, &body);
    }
    if (image->positions.length) {
        ta_name(&body, ta_text("tinyscript.positions"));
        ta_write_byte(&body, 1);
        ta_write(&body, image->positions);
        ta_section(&module, 0, &body);
    }
    if (image->target != TA_TINYSCRIPT_TARGET_WASM && !ta_host_abi(image)) {
        uint32_t bc_entries = 0;
        for (uint32_t i = 0; i < image->count; ++i)
            if (image->functions[i].bc_code.length != 0) ++bc_entries;
        if (bc_entries != 0) {
            ta_name(&body, ta_text("tinyscript.bc"));
            ta_write_byte(&body, 1);
            ta_write_unsigned(&body, bc_entries);
            for (uint32_t i = 0; i < image->count; ++i) {
                if (image->functions[i].bc_code.length == 0) continue;
                ta_write_unsigned(&body, i);
                ta_write(&body, image->functions[i].bc_code);
            }
            ta_section(&module, 0, &body);
        }
        if (image->bc_positions.length != 0) {
            ta_name(&body, ta_text("tinyscript.bc-positions"));
            ta_write_byte(&body, 1);
            ta_write(&body, image->bc_positions);
            ta_section(&module, 0, &body);
        }
    }
    if (image->layouts) {
        ta_name(&body, ta_text("tinyscript.layouts"));
        ta_write_byte(&body, 1);
        ta_write_unsigned(&body, image->layouts->index + 1);
        /* Linked in reverse discovery order; the decoder fills indices
         * backwards so instructions retain their zero-based ordinals. */
        for (const ta_image_layout *layout = image->layouts; layout; layout = layout->previous) {
            ta_write_unsigned(&body, layout->count);
            for (unsigned i = 0; i < layout->count; ++i) ta_write_unsigned(&body, layout->names[i]);
        }
        ta_section(&module, 0, &body);
    }
    ta_debug_sources(&module, &body, image);
    if (image->debug) {
        uint8_t *names = ta_allocate(arena, capacity, 1);
        if (names == NULL) return false;
        ta_buffer scratch = {names, capacity, 0};
        ta_names(&body, image, &scratch);
        ta_section(&module, 0, &body);
    }
    return !module.failed;
}
