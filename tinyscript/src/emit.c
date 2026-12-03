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
    ta_write(writer, arguments);
    ta_write_byte(writer, result == TA_VOID ? 0 : 1);
    if (result != TA_VOID) ta_write_byte(writer, result);
}

static void ta_types(ta_writer *writer, const ta_image *image)
{
    static const uint8_t number[] = {TA_NUMBER};
    static const uint8_t text[] = {TA_BOOLEAN, TA_BOOLEAN};
    ta_write_unsigned(writer, image->count + 4);
    ta_type(writer, (ta_bytes){number, sizeof number}, TA_VOID);
    ta_type(writer, (ta_bytes){text, sizeof text}, TA_VOID);
    ta_type(writer, (ta_bytes){0}, TA_NUMBER);
    ta_type(writer, (ta_bytes){number, sizeof number}, TA_NUMBER);
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        ta_type(writer, (ta_bytes){function->parameter_types, function->parameter_count}, function->result_type);
    }
}

static void ta_imports(ta_writer *writer)
{
    _Static_assert(TA_IMPORT_COUNT == sizeof ta_capabilities / sizeof ta_capabilities[0], "capability count changed");
    ta_write_unsigned(writer, TA_IMPORT_COUNT);
    for (uint32_t index = 0; index < TA_IMPORT_COUNT; ++index) {
        ta_name(writer, ta_text("tinyscript"));
        ta_name(writer, ta_text(ta_capabilities[index].name));
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, ta_capabilities[index].type);
    }
}

static void ta_exports(ta_writer *writer, const ta_image *image)
{
    uint32_t count = 0;
    for (uint32_t index = 0; index < image->count; ++index)
        if (image->functions[index].exported && image->functions[index].source == image->entry_source)
            ++count;
    ta_write_unsigned(writer, count + (image->input_memory ? 1u : 0u));
    if (image->input_memory) {
        ta_name(writer, ta_text("memory"));
        ta_write_byte(writer, 2);
        ta_write_byte(writer, 0);
    }
    for (uint32_t index = 0; index < image->count; ++index) {
        const ta_function *function = &image->functions[index];
        if (!function->exported || function->source != image->entry_source) continue;
        ta_name(writer, function->name);
        ta_write_byte(writer, 0);
        ta_write_unsigned(writer, TA_IMPORT_COUNT + index);
    }
}

static void ta_locals(ta_writer *writer, const ta_function *function)
{
    ta_write_unsigned(writer, function->local_count);
    for (uint32_t index = 0; index < function->local_count; ++index) {
        ta_write_byte(writer, 1);
        ta_write_byte(writer, function->local_types[index]);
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
        ta_write_unsigned(&names, TA_IMPORT_COUNT + index);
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
    ta_types(&body, image);
    ta_section(&module, 1, &body);
    ta_imports(&body);
    ta_section(&module, 2, &body);
    ta_write_unsigned(&body, image->count);
    for (uint32_t index = 0; index < image->count; ++index)
        ta_write_unsigned(&body, index + 4);
    ta_section(&module, 3, &body);
    ta_write_byte(&body, 1);
    ta_write_byte(&body, 0);
    ta_write_unsigned(&body, image->input_memory ? 2u :
                      (uint32_t)((image->data.length + TA_PAGE_BYTES - 1) / TA_PAGE_BYTES));
    ta_section(&module, 5, &body);
    ta_exports(&body, image);
    ta_section(&module, 7, &body);
    ta_bodies(&body, image);
    ta_section(&module, 10, &body);
    if (image->data.length != 0) {
        static const uint8_t data_header[] = {1, 0, 0x41, 0, 0x0b};
        ta_write(&body, (ta_bytes){data_header, sizeof data_header});
        ta_write_unsigned(&body, (uint32_t)image->data.length);
        ta_write(&body, image->data);
        ta_section(&module, 11, &body);
    }
    if (image->debug) {
        uint8_t *names = ta_allocate(arena, capacity, 1);
        if (names == NULL) return false;
        ta_buffer scratch = {names, capacity, 0};
        ta_names(&body, image, &scratch);
        ta_section(&module, 0, &body);
    }
    return !module.failed;
}
