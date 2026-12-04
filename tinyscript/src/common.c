#include "internal.h"

void *ta_allocate(ta_arena *arena, size_t count, size_t alignment)
{
    size_t address = (size_t)(uintptr_t)(arena->data + arena->used);
    size_t padding = (alignment - (address & (alignment - 1))) & (alignment - 1);
    if (padding > arena->capacity - arena->used ||
        count > arena->capacity - arena->used - padding)
        return NULL;
    arena->used += padding;
    void *result = arena->data + arena->used;
    arena->used += count;
    return result;
}

void ta_copy(void *destination, const void *source, size_t length)
{
    uint8_t *output = destination;
    const uint8_t *input = source;
    for (size_t index = 0; index < length; ++index)
        output[index] = input[index];
}

void ta_zero(void *destination, size_t length)
{
    uint8_t *output = destination;
    for (size_t index = 0; index < length; ++index)
        output[index] = 0;
}

ta_bytes ta_text(const char *text)
{
    size_t length = 0;
    while (text[length] != 0)
        ++length;
    return (ta_bytes){(const uint8_t *)text, length};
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

bool ta_equal(ta_bytes left, ta_bytes right)
{
    if (left.length != right.length) return false;
    for (size_t index = 0; index < left.length; ++index)
        if (left.data[index] != right.data[index]) return false;
    return true;
}

void ta_write(ta_writer *writer, ta_bytes bytes)
{
    if (writer->failed || bytes.length > writer->output->capacity - writer->output->length) {
        writer->failed = true;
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

void ta_fail(ta_compilation *compilation, ta_tinyscript_status status,
             ta_tinyscript_diagnostic diagnostic)
{
    if (compilation->status == TA_TINYSCRIPT_OK) {
        compilation->status = status;
        *compilation->diagnostic = diagnostic;
    }
}
