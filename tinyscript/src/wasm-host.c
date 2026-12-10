/* The image a runtime prepares for a module compiled for an external WebAssembly host
 * (TA_TINYSCRIPT_TARGET_WASM, docs/wasm-host.md). Such a module imports the runtime's memory and
 * exception tag, names its variable-width imports with their parameter count after a slash, and keeps
 * its literals in the custom section tinyscript.data; the runtime prepares the same module with its
 * own memory and tag, as ta_tinyscript_prepare reads every image. Only those parts differ: every
 * function, type and table index is the same in both, so a function index means the same function to
 * the engine and to the runtime. */
#include "runtime.h"

enum {
    TA_SECTION_CUSTOM = 0, TA_SECTION_IMPORT = 2, TA_SECTION_MEMORY = 5, TA_SECTION_EXPORT = 7, TA_SECTION_START = 8,
    TA_SECTION_CODE = 10, TA_SECTION_DATA = 11, TA_SECTION_TAG = 13,
    TA_EXTERNAL_FUNCTION = 0, TA_EXTERNAL_TABLE = 1, TA_EXTERNAL_MEMORY = 2, TA_EXTERNAL_TAG = 4,
    TA_ORDER_TAG = 6, /* Tags sit between the memory and global sections. */
};

/* What the host module says that its runtime image writes as sections of its own. */
typedef struct {
    bool tag_imported, memory_exported;
    uint32_t tag_type;
    uint32_t start; /* The function the module exports as tinyscript.start, plus one; or 0. */
    ta_bytes data;
    bool memory_written, data_written;
    /* The functions tinyscript.interpreted lists (their indices, LEB128), whose bodies only call the
     * runtime's run_interpreted/N: the runtime runs their register code, so their bodies trap here. */
    ta_bytes interpreted;
    uint32_t interpreted_count, import_functions;
    /* The functions tinyscript.shadow lists, whose bodies keep a shadow stack frame for the host
     * runtime's collector: their register code takes their place too. */
    ta_bytes shadowed;
    uint32_t shadowed_count;
} ta_host_parts;

static unsigned ta_section_order(uint8_t kind)
{
    return kind == TA_SECTION_TAG ? (unsigned)TA_ORDER_TAG : kind >= 6 ? (unsigned)kind + 1 : kind;
}

static void ta_host_section(ta_writer *out, uint8_t kind, ta_writer *body)
{
    ta_write_byte(out, kind);
    ta_write_unsigned(out, (uint32_t)body->output->length);
    ta_write(out, (ta_bytes){body->output->data, body->output->length});
    /* A body the scratch could not hold: a count from here on would be short, so it is unknown. */
    if (body->failed) {
        out->failed = true;
        if (ta_counting(out->output)) out->output->length = out->output->capacity = SIZE_MAX;
    }
    body->output->length = 0;
    body->failed = false;
}

static void ta_host_name(ta_writer *out, ta_bytes name)
{
    ta_write_unsigned(out, (uint32_t)name.length);
    ta_write(out, name);
}

/* The import section without the memory and the tag, each intrinsic by its name alone. */
static bool ta_host_imports(ta_input *section, ta_writer *body, ta_host_parts *parts)
{
    uint32_t count = ta_unsigned(section), functions = 0;
    size_t start = body->output->length;
    ta_write_unsigned(body, count); /* Rewritten below once the functions are counted. */
    size_t entries = body->output->length;
    for (uint32_t i = 0; i < count && !section->failed; ++i) {
        ta_bytes module = ta_read_name(section), name = ta_read_name(section);
        uint8_t kind = ta_byte(section);
        if (kind == TA_EXTERNAL_MEMORY) {
            if (ta_unsigned(section) & 1u) (void)ta_unsigned(section);
            (void)ta_unsigned(section);
            continue;
        }
        if (kind == TA_EXTERNAL_TAG) {
            if (ta_byte(section) != 0) return false;
            parts->tag_imported = true;
            parts->tag_type = ta_unsigned(section);
            continue;
        }
        if (kind != TA_EXTERNAL_FUNCTION) return false;
        size_t length = 0;
        while (length < name.length && name.data[length] != '/') ++length;
        ta_host_name(body, module);
        ta_host_name(body, (ta_bytes){name.data, length});
        ta_write_byte(body, kind);
        ta_write_unsigned(body, ta_unsigned(section));
        ++functions;
    }
    parts->import_functions = functions;
    if (section->failed || body->failed) return !section->failed;
    /* Every count fits the LEB width it had: functions <= count. Rewrite it at its own width. */
    uint8_t *head = body->output->data + start;
    size_t width = entries - start;
    for (size_t b = 0; b < width; ++b) {
        head[b] = (uint8_t)((functions & 127u) | (b + 1 < width ? 128u : 0u));
        functions >>= 7;
    }
    return true;
}

/* The export section with the tag and the memory exported as an image exports them, and without
 * tinyscript.start, whose function is the image's start function. */
static bool ta_host_exports(ta_input *section, ta_writer *body, ta_host_parts *parts)
{
    uint32_t count = ta_unsigned(section), tables = 0; /* tinyscript.table is the host's. */
    ta_input entries = *section;
    for (uint32_t i = 0; i < count && !entries.failed; ++i) {
        ta_bytes name = ta_read_name(&entries);
        uint8_t kind = ta_byte(&entries);
        uint32_t index = ta_unsigned(&entries);
        if (kind == TA_EXTERNAL_FUNCTION && ta_equal(name, ta_text("tinyscript.start"))) parts->start = index + 1;
        if (kind == TA_EXTERNAL_TABLE) ++tables;
    }
    if (entries.failed) return false;
    ta_write_unsigned(body, count - tables - (parts->start != 0) + parts->tag_imported + parts->memory_exported);
    if (parts->tag_imported) {
        ta_host_name(body, ta_text("tinyscript.exception"));
        ta_write_byte(body, TA_EXTERNAL_TAG);
        ta_write_unsigned(body, 0);
    }
    if (parts->memory_exported) {
        ta_host_name(body, ta_text("memory"));
        ta_write_byte(body, TA_EXTERNAL_MEMORY);
        ta_write_unsigned(body, 0);
    }
    for (uint32_t i = 0; i < count && !section->failed; ++i) {
        ta_bytes name = ta_read_name(section);
        uint8_t kind = ta_byte(section);
        uint32_t index = ta_unsigned(section);
        if ((kind == TA_EXTERNAL_FUNCTION && ta_equal(name, ta_text("tinyscript.start"))) || kind == TA_EXTERNAL_TABLE) continue;
        ta_host_name(body, name);
        ta_write_byte(body, kind);
        ta_write_unsigned(body, index);
    }
    return !section->failed;
}

/* Whether tinyscript.interpreted lists the function. */
static bool ta_host_listed(ta_bytes records, uint32_t count, uint32_t function)
{
    ta_input list = {records, 0, false};
    for (uint32_t i = 0; i < count && !list.failed; ++i)
        if (ta_unsigned(&list) == function) return true;
    return false;
}

static bool ta_host_interpreted(const ta_host_parts *parts, uint32_t function)
{
    return ta_host_listed(parts->interpreted, parts->interpreted_count, function) ||
        ta_host_listed(parts->shadowed, parts->shadowed_count, function);
}

/* The code section with each interpreted function's body an unreachable: nothing runs it, since
 * its register code takes its place, and its call of run_interpreted/N has no slot in the image.
 * So with a function that has a shadow stack frame, whose writes are the host runtime's. */
static bool ta_host_code(ta_input *section, ta_writer *body, const ta_host_parts *parts)
{
    static const uint8_t trap[] = {3, 0, TA_OP_UNREACHABLE, TA_OP_END};
    uint32_t count = ta_unsigned(section);
    ta_write_unsigned(body, count);
    for (uint32_t i = 0; i < count && !section->failed; ++i) {
        ta_bytes code = ta_slice(section, ta_unsigned(section));
        if (ta_host_interpreted(parts, parts->import_functions + i)) {
            ta_write(body, (ta_bytes){trap, sizeof trap});
            continue;
        }
        ta_write_unsigned(body, (uint32_t)code.length);
        ta_write(body, code);
    }
    return !section->failed && section->position == section->bytes.length;
}

/* The memory and tag sections, before the first section that follows them. */
static void ta_host_memory(ta_writer *out, ta_writer *body, ta_host_parts *parts)
{
    if (parts->memory_written) return;
    parts->memory_written = true;
    { /* Always: the module's tinyscript.globals and tinyscript.call address it. */
        ta_write_byte(body, 1);
        ta_write_byte(body, 0);
        ta_write_unsigned(body, (uint32_t)((parts->data.length + TA_PAGE_BYTES - 1) / TA_PAGE_BYTES));
        ta_host_section(out, TA_SECTION_MEMORY, body);
    }
    if (parts->tag_imported) {
        ta_write_byte(body, 1);
        ta_write_byte(body, 0);
        ta_write_unsigned(body, parts->tag_type);
        ta_host_section(out, TA_SECTION_TAG, body);
    }
}

static void ta_host_data(ta_writer *out, ta_writer *body, ta_host_parts *parts)
{
    if (parts->data_written) return;
    parts->data_written = true;
    if (!parts->data.length) return;
    static const uint8_t header[] = {1, 0, TA_OP_I32_CONST, 0, TA_OP_END};
    ta_write(body, (ta_bytes){header, sizeof header});
    ta_write_unsigned(body, (uint32_t)parts->data.length);
    ta_write(body, parts->data);
    ta_host_section(out, TA_SECTION_DATA, body);
}

/* The host module's literals: tinyscript.data's version, its flags (bit 0: the image exports its
 * memory), then the bytes. Found first, since the sections that place them come before it. */
static bool ta_host_find_data(ta_bytes module, ta_host_parts *parts)
{
    ta_input input = {module, 8, false};
    bool host = false;
    while (input.position < module.length && !input.failed) {
        uint8_t kind = ta_byte(&input);
        ta_input section = {ta_slice(&input, ta_unsigned(&input)), 0, false};
        if (kind == TA_SECTION_IMPORT) {
            uint32_t count = ta_unsigned(&section);
            bool memory = false;
            for (uint32_t i = 0; i < count && !section.failed && !memory; ++i) {
                (void)ta_read_name(&section);
                (void)ta_read_name(&section);
                uint8_t external = ta_byte(&section);
                memory = external == TA_EXTERNAL_MEMORY;
                if (external == TA_EXTERNAL_FUNCTION) (void)ta_unsigned(&section);
                else if (external == TA_EXTERNAL_TAG) { (void)ta_byte(&section); (void)ta_unsigned(&section); }
                else if (!memory) return false;
            }
            if (!memory) return false; /* Not a wasm-host module. */
            host = true;
        }
        if (kind != TA_SECTION_CUSTOM) continue;
        ta_bytes name = ta_read_name(&section);
        if (ta_equal(name, ta_text("tinyscript.interpreted"))) {
            if (ta_byte(&section) != 1) return false;
            for (uint32_t slots = ta_unsigned(&section); slots && !section.failed; --slots) {
                (void)ta_unsigned(&section);
                (void)ta_unsigned(&section);
            }
            parts->interpreted_count = ta_unsigned(&section);
            parts->interpreted = ta_slice(&section, section.bytes.length - section.position);
            if (section.failed) return false;
            continue;
        }
        if (ta_equal(name, ta_text("tinyscript.shadow"))) {
            if (ta_byte(&section) != 2) return false;
            (void)ta_unsigned(&section);
            parts->shadowed_count = ta_unsigned(&section);
            parts->shadowed = ta_slice(&section, section.bytes.length - section.position);
            if (section.failed) return false;
            continue;
        }
        if (!ta_equal(name, ta_text("tinyscript.data"))) continue;
        if (ta_byte(&section) != 1) return false;
        parts->memory_exported = (ta_byte(&section) & 1u) != 0;
        parts->data = ta_slice(&section, section.bytes.length - section.position);
        if (section.failed) return false;
    }
    return host && !input.failed;
}

/* The image, written into output from its start. */
static ta_tinyscript_status ta_runtime_image_pass(const ta_tinyscript_runtime_image_request *request, ta_buffer *output)
{
    static const uint8_t header[] = {0, 'a', 's', 'm', 1, 0, 0, 0};
    ta_bytes module = {request->module.data, request->module.length};
    if (
        module.length < sizeof header || !ta_equal((ta_bytes){module.data, sizeof header}, (ta_bytes){header, sizeof header}))
        return TA_TINYSCRIPT_INVALID;
    ta_host_parts parts = {0};
    if (!ta_host_find_data(module, &parts)) return TA_TINYSCRIPT_INVALID;
    ta_buffer scratch = {request->scratch.data, request->scratch.capacity, 0};
    ta_writer out = {output, false}, body = {&scratch, false};
    ta_write(&out, (ta_bytes){header, sizeof header});
    ta_input input = {module, sizeof header, false};
    while (input.position < module.length && !input.failed) {
        uint8_t kind = ta_byte(&input);
        ta_input section = {ta_slice(&input, ta_unsigned(&input)), 0, false};
        if (input.failed) break;
        if (kind == TA_SECTION_CUSTOM) {
            ta_input named = section;
            ta_bytes name = ta_read_name(&named);
            /* The data and the interpreted functions go into the image; the shadow pointer is the
             * host runtime's to read (docs/wasm-host.md, collection). */
            if (ta_equal(name, ta_text("tinyscript.data")) || ta_equal(name, ta_text("tinyscript.interpreted")) ||
                ta_equal(name, ta_text("tinyscript.shadow"))) continue;
            /* A listing's functions are decoded from their bodies, which register code would hide. */
            if (request->listing && (ta_equal(name, ta_text("tinyscript.bc")) || ta_equal(name, ta_text("tinyscript.bc-positions"))))
                continue;
        } else if (ta_section_order(kind) > ta_section_order(TA_SECTION_MEMORY)) {
            ta_host_memory(&out, &body, &parts);
        }
        if (kind != TA_SECTION_CUSTOM && kind != TA_SECTION_CODE && ta_section_order(kind) > ta_section_order(TA_SECTION_CODE))
            ta_host_data(&out, &body, &parts);
        if (kind == TA_SECTION_IMPORT) {
            if (!ta_host_imports(&section, &body, &parts)) return TA_TINYSCRIPT_INVALID;
            ta_host_section(&out, kind, &body);
        } else if (kind == TA_SECTION_EXPORT) {
            if (!ta_host_exports(&section, &body, &parts)) return TA_TINYSCRIPT_INVALID;
            ta_host_section(&out, kind, &body);
            if (parts.start) {
                ta_write_unsigned(&body, parts.start - 1);
                ta_host_section(&out, TA_SECTION_START, &body);
            }
        } else if (kind == TA_SECTION_CODE && !request->listing && (parts.interpreted_count || parts.shadowed_count)) {
            if (!ta_host_code(&section, &body, &parts)) return TA_TINYSCRIPT_INVALID;
            ta_host_section(&out, kind, &body);
        } else {
            ta_write_byte(&out, kind);
            ta_write_unsigned(&out, (uint32_t)section.bytes.length);
            ta_write(&out, section.bytes);
        }
        if (kind == TA_SECTION_CODE) ta_host_data(&out, &body, &parts);
    }
    if (input.failed) return TA_TINYSCRIPT_INVALID;
    ta_host_memory(&out, &body, &parts);
    ta_host_data(&out, &body, &parts);
    bool unknown = ta_counting(output) && output->length == SIZE_MAX;
    return ta_writer_full(&out) || body.failed || unknown ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_runtime_image(const ta_tinyscript_runtime_image_request *request, ta_tinyscript_buffer *image)
{
    if (!request || !image || (image->capacity && !image->data) || (request->scratch.capacity && !request->scratch.data))
        return TA_TINYSCRIPT_INVALID;
    ta_buffer output = {image->data, image->capacity, 0};
    ta_tinyscript_status status = ta_runtime_image_pass(request, &output);
    if (status == TA_TINYSCRIPT_OK) image->length = output.length;
    if (status != TA_TINYSCRIPT_LIMIT) return status;
    /* Made again into a counting buffer: the capacity it needs, or 0 when the scratch ran out. */
    ta_buffer counted = ta_counting_buffer();
    status = ta_runtime_image_pass(request, &counted);
    image->length = status == TA_TINYSCRIPT_OK ? ta_counted(&counted) : 0;
    return status == TA_TINYSCRIPT_OK ? TA_TINYSCRIPT_LIMIT : status;
}
