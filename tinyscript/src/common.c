#include "internal.h"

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

uint8_t ta_counting_mark[1];

void ta_write(ta_writer *writer, ta_bytes bytes)
{
    ta_buffer *output = writer->output;
    if (writer->failed || bytes.length > output->capacity - output->length) {
        writer->failed = true;
        /* A counting buffer counts what does not fit, and its capacity follows, so no writer copies
         * into it. */
        if (output->data == ta_counting_mark) {
            output->length = bytes.length > SIZE_MAX - output->length ? SIZE_MAX : output->length + bytes.length;
            output->capacity = output->length;
        }
        return;
    }
    ta_copy(writer->output->data + writer->output->length, bytes.data, bytes.length);
    writer->output->length += bytes.length;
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
