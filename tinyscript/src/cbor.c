/* The public CBOR codec (include/tinyscript.h): a cursor, a decoder into the caller's items, a writer
 * into the caller's buffer, and host protocol version 2's frames, as the engine reads and writes them
 * (wire.c). No allocation and no recursion. */
#include "wire.h"

static ta_tinyscript_status ta_cbor_refuse(ta_tinyscript_cbor_reader *reader)
{
    reader->status = TA_TINYSCRIPT_INVALID;
    return TA_TINYSCRIPT_INVALID;
}

void ta_tinyscript_cbor_reader_init(ta_tinyscript_cbor_reader *reader, ta_bytes message)
{
    if (!reader) return;
    /* The message is a container of one item, the root, below every real one. */
    *reader = (ta_tinyscript_cbor_reader){.message = message, .depth = 1, .status = TA_TINYSCRIPT_OK};
    reader->remaining[0] = 1;
    if (message.length && !message.data) reader->status = TA_TINYSCRIPT_INVALID;
}

/* The binary64 bits of a binary16 (IEEE 754): sign, five exponent bits, ten fraction bits. */
static uint64_t ta_half_widened(uint64_t half)
{
    uint64_t sign = (half & 0x8000) << 48, exponent = half >> 10 & 0x1f, fraction = half & 0x3ff;
    if (exponent == 0x1f) return sign | UINT64_C(0x7ff0000000000000) | fraction << 42;
    if (exponent) return sign | (exponent - 15 + 1023) << 52 | fraction << 42;
    if (!fraction) return sign;
    /* Subnormal: normalize the fraction. */
    int shift = 0;
    while (!(fraction & 0x400)) fraction <<= 1, ++shift;
    return sign | (uint64_t)(1023 - 14 - shift) << 52 | (fraction & 0x3ff) << 42;
}

static uint64_t ta_single_widened(uint64_t single)
{
    union { uint32_t bits; float value; } narrow = {(uint32_t)single};
    union { double value; uint64_t bits; } wide = {(double)narrow.value};
    /* A NaN keeps its payload's top bits, as binary16's does. */
    if ((single & 0x7f800000) == 0x7f800000 && (single & 0x7fffff))
        return (single & 0x80000000) << 32 | UINT64_C(0x7ff0000000000000) | (single & 0x7fffff) << 29;
    return wide.bits;
}

/* The simple values and floats of major type 7. */
static bool ta_cbor_major7(ta_bytes *input, ta_tinyscript_cbor_item *item)
{
    uint8_t code = input->data[0] & 31;
    ++input->data;
    --input->length;
    if (code >= TA_TINYSCRIPT_CBOR_FALSE && code <= TA_TINYSCRIPT_CBOR_UNDEFINED) {
        item->kind = TA_TINYSCRIPT_CBOR_SIMPLE;
        item->value = code;
        return true;
    }
    if (code < 25 || code > 27) return false;
    size_t width = (size_t)1 << (code - 24);
    if (input->length < width) return false;
    uint64_t bits = 0;
    for (size_t i = 0; i < width; ++i) bits = bits << 8 | input->data[i];
    input->data += width;
    input->length -= width;
    item->kind = TA_TINYSCRIPT_CBOR_FLOAT;
    item->value = code == 25 ? ta_half_widened(bits) : code == 26 ? ta_single_widened(bits) : bits;
    return true;
}

ta_tinyscript_status ta_tinyscript_cbor_read(ta_tinyscript_cbor_reader *reader, ta_tinyscript_cbor_item *item)
{
    if (!reader) return TA_TINYSCRIPT_INVALID;
    if (!item) return ta_cbor_refuse(reader);
    if (reader->status != TA_TINYSCRIPT_OK) return (ta_tinyscript_status)reader->status;
    while (reader->depth && !reader->remaining[reader->depth - 1]) --reader->depth;
    if (!reader->depth) return reader->at == reader->message.length ? TA_TINYSCRIPT_DONE : ta_cbor_refuse(reader);
    ta_bytes input = {reader->message.data + reader->at, reader->message.length - reader->at};
    if (!input.length) return ta_cbor_refuse(reader);
    --reader->remaining[reader->depth - 1];
    *item = (ta_tinyscript_cbor_item){.depth = reader->depth - 1};
    uint8_t major = (uint8_t)(input.data[0] >> 5);
    uint64_t argument = 0;
    if (major == 7) {
        if (!ta_cbor_major7(&input, item)) return ta_cbor_refuse(reader);
    } else if (!ta_cbor_read_head(&input, major, &argument)) return ta_cbor_refuse(reader);
    switch (major) {
        case TA_CBOR_UNSIGNED: case TA_CBOR_NEGATIVE:
            item->kind = major == TA_CBOR_UNSIGNED ? TA_TINYSCRIPT_CBOR_UNSIGNED : TA_TINYSCRIPT_CBOR_NEGATIVE;
            item->value = argument;
            break;
        case TA_CBOR_BYTES: case TA_CBOR_TEXT:
            if (argument > input.length || argument > UINT32_MAX) return ta_cbor_refuse(reader);
            item->kind = major == TA_CBOR_BYTES ? TA_TINYSCRIPT_CBOR_BYTES : TA_TINYSCRIPT_CBOR_TEXT;
            item->count = (uint32_t)argument;
            item->bytes = (ta_bytes){input.data, (size_t)argument};
            if (major == TA_CBOR_TEXT && !ta_valid_utf8(item->bytes)) return ta_cbor_refuse(reader);
            input.data += argument;
            input.length -= (size_t)argument;
            break;
        case TA_CBOR_ARRAY: case TA_CBOR_MAP: case TA_CBOR_TAG: {
            /* Every item takes a byte at least: a count past the input is refused here. */
            uint64_t items = major == TA_CBOR_MAP ? argument * 2 : major == TA_CBOR_TAG ? 1 : argument;
            /* A count is 32 bits; a tag is any of 64. */
            if ((major != TA_CBOR_TAG && argument > UINT32_MAX) || items > input.length || reader->depth > TA_TINYSCRIPT_CBOR_DEPTH)
                return ta_cbor_refuse(reader);
            item->kind = major == TA_CBOR_ARRAY ? TA_TINYSCRIPT_CBOR_ARRAY : major == TA_CBOR_MAP ? TA_TINYSCRIPT_CBOR_MAP : TA_TINYSCRIPT_CBOR_TAG;
            if (major == TA_CBOR_TAG) item->value = argument;
            else item->count = (uint32_t)argument;
            reader->remaining[reader->depth++] = items;
            break;
        }
        default: break;
    }
    reader->at = (size_t)(input.data - reader->message.data);
    return TA_TINYSCRIPT_OK;
}

ta_tinyscript_status ta_tinyscript_cbor_decode(ta_tinyscript_cbor_document *document)
{
    if (!document) return TA_TINYSCRIPT_INVALID;
    document->count = 0;
    if (document->capacity && !document->items) return TA_TINYSCRIPT_INVALID;
    ta_tinyscript_cbor_reader reader;
    ta_tinyscript_cbor_reader_init(&reader, document->message);
    uint32_t count = 0;
    ta_tinyscript_cbor_item item;
    ta_tinyscript_status status;
    while ((status = ta_tinyscript_cbor_read(&reader, &item)) == TA_TINYSCRIPT_OK) {
        if (count == UINT32_MAX) return TA_TINYSCRIPT_INVALID;
        if (count < document->capacity) document->items[count] = item;
        ++count;
    }
    if (status != TA_TINYSCRIPT_DONE) return status;
    document->count = count;
    return count > document->capacity ? TA_TINYSCRIPT_LIMIT : TA_TINYSCRIPT_OK;
}

uint32_t ta_tinyscript_cbor_next(const ta_tinyscript_cbor_document *document, uint32_t at)
{
    if (!document || !document->items) return UINT32_MAX;
    uint64_t pending = 1;
    while (pending) {
        if (at >= document->count || at >= document->capacity) return UINT32_MAX;
        const ta_tinyscript_cbor_item *item = &document->items[at++];
        --pending;
        pending += item->kind == TA_TINYSCRIPT_CBOR_ARRAY ? item->count :
            item->kind == TA_TINYSCRIPT_CBOR_MAP ? 2 * (uint64_t)item->count : item->kind == TA_TINYSCRIPT_CBOR_TAG;
    }
    return at;
}

uint32_t ta_tinyscript_cbor_member(const ta_tinyscript_cbor_document *document, uint32_t map, ta_bytes key)
{
    if (!document || !document->items || (key.length && !key.data)) return UINT32_MAX;
    if (map >= document->count || map >= document->capacity || document->items[map].kind != TA_TINYSCRIPT_CBOR_MAP) return UINT32_MAX;
    uint32_t at = map + 1;
    for (uint32_t pair = 0; pair < document->items[map].count && at != UINT32_MAX; ++pair) {
        uint32_t value = ta_tinyscript_cbor_next(document, at);
        if (value == UINT32_MAX) return UINT32_MAX;
        const ta_tinyscript_cbor_item *name = &document->items[at];
        if (name->kind == TA_TINYSCRIPT_CBOR_TEXT && ta_equal(name->bytes, key)) return value;
        at = ta_tinyscript_cbor_next(document, value);
    }
    return UINT32_MAX;
}

void ta_tinyscript_cbor_writer_init(ta_tinyscript_cbor_writer *writer, ta_buffer *output)
{
    if (!writer) return;
    *writer = (ta_tinyscript_cbor_writer){.output = output, .status = TA_TINYSCRIPT_OK};
    if (!output || (output->capacity && !output->data)) writer->status = TA_TINYSCRIPT_INVALID;
    else output->length = 0;
}

static void ta_cbor_put(ta_tinyscript_cbor_writer *writer, ta_bytes bytes)
{
    ta_buffer *output = writer->output;
    if (output->length <= output->capacity && bytes.length <= output->capacity - output->length) {
        if (bytes.length) ta_copy(output->data + output->length, bytes.data, bytes.length);
    } else if (writer->status == TA_TINYSCRIPT_OK) writer->status = TA_TINYSCRIPT_LIMIT;
    output->length += bytes.length;
}

static void ta_cbor_invalid(ta_tinyscript_cbor_writer *writer)
{
    if (writer) writer->status = TA_TINYSCRIPT_INVALID;
}

/* An item's place: the next of its container's, or the one item; false (INVALID) past either. */
static bool ta_cbor_place(ta_tinyscript_cbor_writer *writer)
{
    if (!writer || !writer->output || writer->status == TA_TINYSCRIPT_INVALID) return false;
    while (writer->depth && !writer->remaining[writer->depth - 1]) --writer->depth;
    if (writer->depth) --writer->remaining[writer->depth - 1];
    else if (writer->items++) writer->status = TA_TINYSCRIPT_INVALID;
    return writer->status != TA_TINYSCRIPT_INVALID;
}

static void ta_cbor_put_head(ta_tinyscript_cbor_writer *writer, uint8_t major, uint64_t value)
{
    uint8_t head[9];
    ta_buffer buffer = {head, sizeof head, 0};
    ta_writer bytes = {&buffer, false};
    ta_cbor_head(&bytes, major, value);
    ta_cbor_put(writer, (ta_bytes){head, buffer.length});
}

static void ta_cbor_open(ta_tinyscript_cbor_writer *writer, uint8_t major, uint64_t items)
{
    /* The limit counts the containers around an item, an empty one's too, as the reader does. */
    if (!ta_cbor_place(writer)) return;
    if (writer->depth >= TA_TINYSCRIPT_CBOR_DEPTH) {
        writer->status = TA_TINYSCRIPT_INVALID;
        return;
    }
    ta_cbor_put_head(writer, major, major == TA_CBOR_MAP ? items / 2 : major == TA_CBOR_TAG ? 0 : items);
    if (items) writer->remaining[writer->depth++] = items;
}

void ta_tinyscript_cbor_write_array(ta_tinyscript_cbor_writer *writer, uint32_t items)
{
    ta_cbor_open(writer, TA_CBOR_ARRAY, items);
}

void ta_tinyscript_cbor_write_map(ta_tinyscript_cbor_writer *writer, uint32_t pairs)
{
    ta_cbor_open(writer, TA_CBOR_MAP, 2 * (uint64_t)pairs);
}

void ta_tinyscript_cbor_write_tag(ta_tinyscript_cbor_writer *writer, uint64_t tag)
{
    if (!ta_cbor_place(writer)) return;
    if (writer->depth >= TA_TINYSCRIPT_CBOR_DEPTH) {
        writer->status = TA_TINYSCRIPT_INVALID;
        return;
    }
    ta_cbor_put_head(writer, TA_CBOR_TAG, tag);
    writer->remaining[writer->depth++] = 1;
}

static void ta_cbor_put_span(ta_tinyscript_cbor_writer *writer, uint8_t major, ta_bytes bytes)
{
    if (bytes.length && !bytes.data) ta_cbor_invalid(writer);
    if (!ta_cbor_place(writer)) return;
    ta_cbor_put_head(writer, major, bytes.length);
    ta_cbor_put(writer, bytes);
}

void ta_tinyscript_cbor_write_text(ta_tinyscript_cbor_writer *writer, ta_bytes text)
{
    if (text.length && text.data && !ta_valid_utf8(text)) ta_cbor_invalid(writer);
    ta_cbor_put_span(writer, TA_CBOR_TEXT, text);
}

void ta_tinyscript_cbor_write_bytes(ta_tinyscript_cbor_writer *writer, ta_bytes bytes)
{
    ta_cbor_put_span(writer, TA_CBOR_BYTES, bytes);
}

void ta_tinyscript_cbor_write_unsigned(ta_tinyscript_cbor_writer *writer, uint64_t value)
{
    if (ta_cbor_place(writer)) ta_cbor_put_head(writer, TA_CBOR_UNSIGNED, value);
}

void ta_tinyscript_cbor_write_negative(ta_tinyscript_cbor_writer *writer, uint64_t n)
{
    if (ta_cbor_place(writer)) ta_cbor_put_head(writer, TA_CBOR_NEGATIVE, n);
}

void ta_tinyscript_cbor_write_number(ta_tinyscript_cbor_writer *writer, double number)
{
    static const double safe = 9007199254740991.0;
    union { double value; uint64_t bits; } pun = {number};
    if (number >= -safe && number <= safe && number == (double)(int64_t)number && pun.bits != UINT64_C(0x8000000000000000)) {
        if (number >= 0) ta_tinyscript_cbor_write_unsigned(writer, (uint64_t)number);
        else ta_tinyscript_cbor_write_negative(writer, (uint64_t)(-1 - (int64_t)number));
        return;
    }
    if (!ta_cbor_place(writer)) return;
    if (number != number) pun.bits = UINT64_C(0x7ff8000000000000);
    uint8_t bytes[9] = {TA_CBOR_FLOAT64};
    for (unsigned i = 0; i < 8; ++i) bytes[1 + i] = (uint8_t)(pun.bits >> (56 - 8 * i));
    ta_cbor_put(writer, (ta_bytes){bytes, sizeof bytes});
}

void ta_tinyscript_cbor_write_simple(ta_tinyscript_cbor_writer *writer, uint32_t simple)
{
    if (simple < TA_TINYSCRIPT_CBOR_FALSE || simple > TA_TINYSCRIPT_CBOR_UNDEFINED) ta_cbor_invalid(writer);
    if (!ta_cbor_place(writer)) return;
    uint8_t byte = (uint8_t)(0xe0 | simple);
    ta_cbor_put(writer, (ta_bytes){&byte, 1});
}

ta_tinyscript_status ta_tinyscript_cbor_writer_end(const ta_tinyscript_cbor_writer *writer)
{
    /* An item left unfinished is INVALID, also when output was short. */
    if (!writer || !writer->output || writer->status == TA_TINYSCRIPT_INVALID) return TA_TINYSCRIPT_INVALID;
    uint32_t depth = writer->depth;
    while (depth && !writer->remaining[depth - 1]) --depth;
    if (depth || writer->items != 1) return TA_TINYSCRIPT_INVALID;
    return (ta_tinyscript_status)writer->status;
}

ta_tinyscript_status ta_tinyscript_cbor_read_frame(ta_bytes message, ta_tinyscript_cbor_frame *frame)
{
    ta_wire_frame wire;
    if (!frame) return TA_TINYSCRIPT_INVALID;
    *frame = (ta_tinyscript_cbor_frame){0};
    if ((message.length && !message.data) || !ta_wire_read_frame(message, &wire) || !ta_valid_utf8(wire.method)) return TA_TINYSCRIPT_INVALID;
    *frame = (ta_tinyscript_cbor_frame){wire.kind, wire.id, wire.method, wire.arguments, wire.value};
    return TA_TINYSCRIPT_OK;
}

void ta_tinyscript_cbor_write_frame(ta_tinyscript_cbor_writer *writer, const ta_tinyscript_cbor_frame *frame)
{
    if (!frame || frame->kind >= TA_WIRE_KINDS || (frame->method.length && !frame->method.data)) {
        ta_cbor_invalid(writer);
        return;
    }
    const ta_wire_frame_rule *rule = &ta_wire_frame_rules[frame->kind];
    ta_tinyscript_cbor_write_array(writer, rule->arity);
    ta_tinyscript_cbor_write_unsigned(writer, frame->kind);
    /* The fields between the kind and the last, which the caller writes. */
    for (uint32_t index = 1; index + 1 < rule->arity; ++index) {
        if (rule->fields[index].cbor == TA_WIRE_CBOR_UNSIGNED) {
            if (frame->id < rule->fields[index].least) ta_cbor_invalid(writer);
            ta_tinyscript_cbor_write_unsigned(writer, frame->id);
        } else {
            if (frame->method.length < rule->fields[index].least) ta_cbor_invalid(writer);
            ta_tinyscript_cbor_write_text(writer, frame->method);
        }
    }
}
