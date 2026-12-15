#include "internal.h"
#include "instructions.inc"

/* Out of the bump path: an arena without overflow blocks has no more room. Overflow blocks align
 * to 8, the most a heap allocation asks for. */
__attribute__((noinline)) void *ta_allocate_beyond(ta_arena *arena, size_t count)
{
    return arena->spill ? ta_spill_allocate(arena, count, 8) : NULL;
}

bool ta_heap_room_grow(ta_arena *arena, ta_buffer *room)
{
    if (!arena->spill || room->capacity > SIZE_MAX / 4) return false;
    size_t bytes = room->capacity * 2 > 4096 ? room->capacity * 2 : 4096;
    uint8_t *data = ta_spill_allocate(arena, bytes, 8);
    if (!data) return false;
    *room = (ta_buffer){data, bytes, 0};
    return true;
}

void ta_heap_room_keep(ta_arena *arena, const ta_buffer *room)
{
    if (room->data == arena->data + arena->used) arena->used += room->length;
}

/* Source text is UTF-8. JavaScript strings are sequences of UTF-16 code
 * units and may contain an unpaired surrogate, including in strict mode. */
bool ta_source_point(ta_bytes text, size_t *position, uint32_t *point)
{
    uint8_t first = text.data[(*position)++];
    if (first < 0x80) {
        *point = first;
        return true;
    }
    if (first < 0xc2 || first > 0xf4) return false;
    size_t count = first < 0xe0 ? 1u : first < 0xf0 ? 2u : 3u;
    if (count > text.length - *position) return false;
    uint32_t value = first & (0x3fu >> count);
    for (size_t i = 0; i < count; ++i) {
        uint8_t next = text.data[(*position)++];
        if ((next & 0xc0) != 0x80) return false;
        value = (value << 6) | (next & 0x3fu);
    }
    static const uint32_t minimum[] = {0, 0x80, 0x800, 0x10000};
    if (value < minimum[count] || value > 0x10ffff || (value >= 0xd800 && value <= 0xdfff)) return false;
    *point = value;
    return true;
}

bool ta_valid_utf8(ta_bytes text)
{
    for (size_t offset = 0; offset < text.length;) {
        uint32_t point;
        if (!ta_source_point(text, &offset, &point)) return false;
    }
    return true;
}

uint8_t ta_byte(ta_input *input)
{
    if (input->position >= input->bytes.length) {
        input->failed = true;
        return 0;
    }
    return input->bytes.data[input->position++];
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

uint64_t ta_leb_unsigned(ta_input *input, uint32_t bits)
{
    uint64_t value = 0;
    for (uint32_t shift = 0; shift < bits; shift += 7) {
        uint8_t byte = ta_byte(input);
        uint32_t left = bits - shift;
        if (input->failed || (left < 7 && (byte & 127) >> left)) break;
        value |= (uint64_t)(byte & 127) << shift;
        if (!(byte & 128)) return value;
    }
    input->failed = true;
    return 0;
}

int64_t ta_leb_signed(ta_input *input, uint32_t bits)
{
    uint64_t value = 0;
    for (uint32_t shift = 0; shift < bits; shift += 7) {
        uint8_t byte = ta_byte(input);
        uint32_t left = bits - shift;
        /* The last byte's sign bit and the bits above it are all alike. */
        uint32_t sign = left < 7 ? 127u & ~((1u << (left - 1)) - 1u) : 0;
        if (input->failed || ((byte & sign) != 0 && (byte & sign) != sign)) break;
        value |= (uint64_t)(byte & 127) << shift;
        if (!(byte & 128)) {
            if (shift + 7 < 64 && (byte & 64)) value |= UINT64_MAX << (shift + 7);
            return (int64_t)value;
        }
    }
    input->failed = true;
    return 0;
}

uint32_t ta_unsigned(ta_input *input)
{
    return (uint32_t)ta_leb_unsigned(input, 32);
}

void ta_skip_number(ta_input *input)
{
    while (!input->failed && (ta_byte(input) & 128)) {}
}

ta_bytes ta_read_name(ta_input *input)
{
    uint32_t length = ta_unsigned(input);
    ta_bytes name = ta_slice(input, length);
    if (!ta_valid_utf8(name)) input->failed = true;
    return name;
}

void ta_copy_long(void *destination, const void *source, size_t length)
{
    typedef struct { uint64_t words[4]; } ta_copy_block;
    _Static_assert(sizeof(ta_copy_block) == TA_COPY_SHORT, "a long copy is longer than a block");
    uint8_t *output = destination;
    const uint8_t *input = source;
    /* A copy up into an overlapping range goes backwards. */
    if ((uintptr_t)output - (uintptr_t)input < length) {
        for (size_t index = length; index; --index) output[index - 1] = input[index - 1];
        return;
    }
    /* Blocks forward, each read whole before it is written, so a copy down into an overlapping range
     * stays right; the last block or less is a short copy. */
    size_t index = 0;
    for (; length - index > sizeof(ta_copy_block); index += sizeof(ta_copy_block)) {
        ta_copy_block block;
        __builtin_memcpy(&block, input + index, sizeof block);
        __builtin_memcpy(output + index, &block, sizeof block);
    }
    output += index;
    input += index;
    length -= index;
    ta_copy_short(output, input, length);
}

/* Blocks of TA_COPY_SHORT bytes, each one store sequence (an executor's caches are kilobytes), then
 * the bytes past the last block. */
void ta_zero(void *destination, size_t length)
{
    uint8_t *output = destination;
    size_t index = 0;
    for (; length - index >= TA_COPY_SHORT; index += TA_COPY_SHORT) __builtin_memset(output + index, 0, TA_COPY_SHORT);
    for (; index < length; ++index)
        output[index] = 0;
}

ta_bytes ta_text(const char *text)
{
    size_t length = 0;
    while (text[length] != 0)
        ++length;
    return (ta_bytes){(const uint8_t *)text, length};
}

/* Static literal layouts describe ordinary string properties only. Numeric
 * keys and the special literal prototype setter take the ordinary path. */
bool ta_image_field_name(ta_bytes units)
{
    if (!units.length || units.length % 2) return false;
    unsigned first = units.data[0];
    if (!units.data[1] && ((first >= '0' && first <= '9') || first == '-' || first == '+' || first == '.')) return false;
    static const uint8_t proto[] = "_\0_\0p\0r\0o\0t\0o\0_\0_";
    static const uint8_t nan[] = "N\0a\0N";
    static const uint8_t infinity[] = "I\0n\0f\0i\0n\0i\0t\0y";
    return !ta_equal(units, (ta_bytes){proto, sizeof proto}) && !ta_equal(units, (ta_bytes){nan, sizeof nan}) &&
        !ta_equal(units, (ta_bytes){infinity, sizeof infinity});
}

bool ta_has_line_break(ta_bytes bytes, size_t start, size_t end)
{
    for (size_t index = start; index < end; ++index) {
        uint8_t byte = bytes.data[index];
        if (byte == '\n' || byte == '\r') return true;
        if (byte == 0xe2 && end - index >= 3 && bytes.data[index + 1] == 0x80 &&
            (bytes.data[index + 2] == 0xa8 || bytes.data[index + 2] == 0xa9)) return true;
    }
    return false;
}

bool ta_equal_units(ta_bytes left, ta_bytes right)
{
    size_t index = 0;
    for (; index + 8 <= left.length; index += 8) {
        uint64_t a = 0, b = 0;
        for (unsigned k = 0; k < 8; ++k) {
            a |= (uint64_t)left.data[index + k] << (8 * k);
            b |= (uint64_t)right.data[index + k] << (8 * k);
        }
        if (a != b) return false;
    }
    for (; index < left.length; ++index)
        if (left.data[index] != right.data[index]) return false;
    return true;
}

void ta_write(ta_writer *writer, ta_bytes bytes)
{
    ta_buffer *output = writer->output;
    if (writer->failed || bytes.length > output->capacity - output->length) {
        writer->failed = true;
        /* The count's capacity follows it, so nothing copies into its buffer. */
        if (writer->counting) {
            output->length = bytes.length > SIZE_MAX - output->length ? SIZE_MAX : output->length + bytes.length;
            output->capacity = output->length;
        }
        return;
    }
    ta_copy(writer->output->data + writer->output->length, bytes.data, bytes.length);
    writer->output->length += bytes.length;
}

bool ta_buffer_put(ta_buffer *output, ta_bytes bytes)
{
    bool fits = output->length <= output->capacity && bytes.length <= output->capacity - output->length;
    if (fits && bytes.length) ta_copy(output->data + output->length, bytes.data, bytes.length);
    output->length += bytes.length;
    return fits;
}

void ta_write_byte(ta_writer *writer, uint8_t value)
{
    ta_write(writer, (ta_bytes){&value, 1});
}

void ta_write_unsigned(ta_writer *writer, uint32_t value)
{
    do {
        uint8_t byte = (uint8_t)(value & 127);
        value >>= 7;
        ta_write_byte(writer, (uint8_t)(byte | (value != 0 ? 128 : 0)));
    } while (value != 0);
}

void ta_write_signed64(ta_writer *writer, uint64_t bits)
{
    bool more;
    do {
        uint8_t byte = (uint8_t)(bits & 127);
        bits = (bits >> 63) ? ~(~bits >> 7) : bits >> 7;
        more = !((bits == 0 && (byte & 64) == 0) || (bits == UINT64_MAX && (byte & 64) != 0));
        ta_write_byte(writer, (uint8_t)(byte | (more ? 128 : 0)));
    } while (more);
}

void ta_write_signed(ta_writer *writer, int32_t value)
{
    ta_write_signed64(writer, (uint64_t)(int64_t)value);
}

void ta_write_double(ta_writer *writer, double value)
{
    uint64_t bits;
    ta_copy(&bits, &value, sizeof bits);
    for (uint32_t index = 0; index < 8; ++index)
        ta_write_byte(writer, (uint8_t)(bits >> (index * 8)));
}

void ta_write_text(ta_writer *writer, const char *text)
{
    ta_write(writer, ta_text(text));
}

void ta_write_decimal(ta_writer *writer, uint32_t value)
{
    uint32_t divisor = 1;
    while (value / divisor >= 10)
        divisor *= 10;
    do {
        ta_write_byte(writer, (uint8_t)('0' + value / divisor));
        value %= divisor;
        divisor /= 10;
    } while (divisor != 0);
}

uint32_t ta_source_shift_of(const ta_compilation *compilation, uint32_t source)
{
    for (const ta_source_shift *shift = compilation->shifts; shift != NULL; shift = shift->next)
        if (shift->source == source) return shift->shift;
    return 0;
}

void ta_fail(ta_compilation *compilation, ta_tinyscript_status status,
             ta_tinyscript_diagnostic diagnostic)
{
    if (compilation->status == TA_TINYSCRIPT_OK) {
        compilation->status = status;
        if (diagnostic.message != NULL && diagnostic.source < compilation->source_count && diagnostic.name.data == NULL) {
            diagnostic.name = compilation->sources[diagnostic.source].name;
            uint32_t shift = ta_source_shift_of(compilation, diagnostic.source);
            diagnostic.offset = diagnostic.offset > shift ? diagnostic.offset - shift : 0;
        }
        *compilation->diagnostic = diagnostic;
    }
}

void ta_arena_trim(ta_arena *arena, const void *end, size_t bytes)
{
    if ((const uint8_t *)end == arena->data + arena->used) arena->used -= bytes;
}

/* What the bytecode emitter and the image loader both hold an instruction to: the operators a
 * compare or an integer instruction carries in c, and the fused instruction that stands for an
 * intrinsic (0: none). */
bool ta_bc_is_i32_arith(uint8_t opcode)
{
    return opcode == TA_OP_I32_ADD || opcode == TA_OP_I32_SUB || opcode == TA_OP_I32_MUL ||
           opcode == TA_OP_I32_AND || opcode == TA_OP_I32_OR || opcode == TA_OP_I32_XOR ||
           opcode == TA_OP_I32_SHL || opcode == TA_OP_I32_SHR_S || opcode == TA_OP_I32_SHR_U;
}

bool ta_bc_is_i32_cmp(uint8_t opcode)
{
    return opcode == TA_OP_I32_EQ || opcode == TA_OP_I32_NE || opcode == TA_OP_I32_LT_S ||
           opcode == TA_OP_I32_GT_S || opcode == TA_OP_I32_LE_S || opcode == TA_OP_I32_GE_S;
}

bool ta_bc_is_f64_cmp(uint8_t opcode)
{
    return opcode >= TA_OP_F64_EQ && opcode <= TA_OP_F64_GE;
}

uint8_t ta_bc_intrinsic_opcode(uint32_t intrinsic)
{
    if (intrinsic >= TA_ALL_INTRINSICS && intrinsic < TA_ALL_INTRINSICS + TA_LITERAL_FIELDS)
        return TA_BC_SHAPE_LITERAL;
    switch (intrinsic) {
        case TA_INTRINSIC_VALUE_NUMBER: return TA_BC_VALUE_NUMBER;
        case TA_INTRINSIC_NUMBER_INT32: return TA_BC_NUMBER_INT32;
        case TA_INTRINSIC_VALUE_ADD: return TA_BC_VALUE_ADD;
        case TA_INTRINSIC_VALUE_ARITHMETIC: return TA_BC_VALUE_ARITH;
        case TA_INTRINSIC_VALUE_RELATIONAL: return TA_BC_VALUE_REL;
        case TA_INTRINSIC_VALUE_EQUAL: return TA_BC_VALUE_EQUAL;
        case TA_INTRINSIC_VALUE_TRUTH: return TA_BC_VALUE_TRUTH;
        case TA_INTRINSIC_VALUE_READ_FIELD: return TA_BC_VALUE_READ_FIELD;
        case TA_INTRINSIC_OBJECT_READ_FIELD: return TA_BC_OBJECT_READ_FIELD;
        case TA_INTRINSIC_SHAPE_READ: return TA_BC_SHAPE_READ;
        case TA_INTRINSIC_SHAPE_WRITE: return TA_BC_SHAPE_WRITE;
        case TA_INTRINSIC_CELL_READ: return TA_BC_CELL_READ;
        case TA_INTRINSIC_CELL_WRITE: return TA_BC_CELL_WRITE;
        case TA_INTRINSIC_CLOSURE_CELL: return TA_BC_CLOSURE_CELL;
        case TA_INTRINSIC_READ_INTRINSIC_BINDING: return TA_BC_INTRINSIC_BINDING;
        case TA_INTRINSIC_STATIC_ORIGINAL: return TA_BC_STATIC_ORIGINAL;
        case TA_INTRINSIC_GLOBAL_OBJECT: return TA_BC_GLOBAL_OBJECT;
        case TA_INTRINSIC_REQUIRE_OBJECT: return TA_BC_REQUIRE_OBJECT;
        case TA_INTRINSIC_RESUME_KIND: return TA_BC_RESUME_KIND;
        case TA_INTRINSIC_DISPATCH_SLOT: return TA_BC_DISPATCH_SLOT;
        case TA_INTRINSIC_NUMBER_CASE_INDEX: return TA_BC_CASE_INDEX;
        case TA_INTRINSIC_MODULE_INITIALIZED: return TA_BC_MODULE_INITIALIZED;
        case TA_INTRINSIC_PROPERTY_READ: return TA_BC_PROPERTY_READ;
        case TA_INTRINSIC_PROPERTY_WRITE: return TA_BC_PROPERTY_WRITE;
        case TA_INTRINSIC_PROPERTY_HAS: return TA_BC_PROPERTY_HAS;
        case TA_INTRINSIC_NUMBER_REMAINDER: return TA_BC_REMAINDER;
        case TA_INTRINSIC_CALL_UNARY: return TA_BC_CALL_UNARY;
        case TA_INTRINSIC_VALUE_DEFAULT: return TA_BC_DEFAULT;
        case TA_INTRINSIC_VALUE_NUMERIC_PLUS:
        case TA_INTRINSIC_VALUE_TO_NUMBER: return TA_BC_TO_NUMBER;
        case TA_INTRINSIC_MAP_GET: return TA_BC_MAP_GET;
        case TA_INTRINSIC_MAP_HAS: return TA_BC_MAP_HAS;
        case TA_INTRINSIC_ITER_STEP: return TA_BC_ITER_STEP;
        case TA_INTRINSIC_ARRAY_NEW: return TA_BC_ARRAY_NEW;
        case TA_INTRINSIC_ARRAY_APPEND: return TA_BC_ARRAY_APPEND;
        case TA_INTRINSIC_ARRAY_READ: return TA_BC_ARRAY_READ;
        case TA_INTRINSIC_ARRAY_LENGTH: return TA_BC_ARRAY_LENGTH;
        case TA_INTRINSIC_ARRAY_WRITE: return TA_BC_ARRAY_WRITE;
        case TA_INTRINSIC_SHAPE_LITERAL: return TA_BC_SHAPE_LITERAL;
        case TA_INTRINSIC_OBJECT_LITERAL: return TA_BC_OBJECT_LITERAL;
        case TA_INTRINSIC_STRING_EQUAL: return TA_BC_STRING_EQUAL;
        case TA_INTRINSIC_VALUE_TYPEOF: return TA_BC_VALUE_TYPEOF;
        case TA_INTRINSIC_INSTANCE_METHOD: return TA_BC_INSTANCE_METHOD;
        case TA_INTRINSIC_ORDINARY_INSTANCE: return TA_BC_ORDINARY_INSTANCE;
        case TA_INTRINSIC_CELL_NEW: return TA_BC_CELL_NEW;
        case TA_INTRINSIC_CELL_INIT: return TA_BC_CELL_INIT;
        case TA_INTRINSIC_CLOSURE_NEW: return TA_BC_CLOSURE_NEW;
        case TA_INTRINSIC_CLOSURE_CAPTURE: return TA_BC_CLOSURE_CAPTURE;
        case TA_INTRINSIC_OBJECT_DEFINE: return TA_BC_OBJECT_DEFINE;
        default: return 0;
    }
}
