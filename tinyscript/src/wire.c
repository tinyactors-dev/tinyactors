#include "wire.h"
#include "instructions.inc"

static void ta_cbor_bytes(ta_writer *writer, uint64_t value, uint32_t width)
{
    while (width != 0) {
        --width;
        ta_write_byte(writer, (uint8_t)(value >> (width * 8)));
    }
}

void ta_cbor_head(ta_writer *writer, uint8_t major, uint64_t value)
{
    uint8_t prefix = (uint8_t)(major << 5);
    if (value < 24) {
        ta_write_byte(writer, (uint8_t)(prefix | value));
        return;
    }
    uint8_t size_code = value <= UINT8_MAX ? 24 : value <= UINT16_MAX ? 25 : value <= UINT32_MAX ? 26 : 27;
    ta_write_byte(writer, (uint8_t)(prefix | size_code));
    ta_cbor_bytes(writer, value, 1u << (size_code - 24));
}

static bool ta_wire_join_size(ta_bytes separator, const ta_wire_join *join, size_t *length)
{
    *length = 0;
    for (uint32_t index = 0; index < join->count; ++index) {
        size_t part = join->parts[index].length;
        if (index != 0) {
            if (separator.length > SIZE_MAX - *length) return false;
            *length += separator.length;
        }
        if (part > SIZE_MAX - *length) return false;
        *length += part;
    }
    return true;
}

void ta_wire_value_write(ta_writer *writer, const ta_wire_value *value, const ta_wire_join *join)
{
    switch (value->kind) {
        case TA_WIRE_NULL:
            ta_write_byte(writer, TA_CBOR_NULL);
            break;
        case TA_WIRE_NUMBER: {
            uint64_t bits;
            ta_copy(&bits, &value->number, sizeof bits);
            if ((bits & UINT64_C(0x7fffffffffffffff)) > UINT64_C(0x7ff0000000000000))
                bits = UINT64_C(0x7ff8000000000000);
            ta_write_byte(writer, TA_CBOR_FLOAT64);
            ta_cbor_bytes(writer, bits, 8);
            break;
        }
        case TA_WIRE_BIGINT_POSITIVE: case TA_WIRE_BIGINT_NEGATIVE:
            ta_cbor_head(writer, TA_CBOR_TAG, value->kind == TA_WIRE_BIGINT_POSITIVE ?
                TA_CBOR_POSITIVE_BIGNUM : TA_CBOR_NEGATIVE_BIGNUM);
            ta_cbor_head(writer, TA_CBOR_BYTES, value->bytes.length);
            ta_write(writer, value->bytes);
            break;
        case TA_WIRE_TEXT:
            ta_cbor_head(writer, TA_CBOR_TEXT, value->bytes.length);
            ta_write(writer, value->bytes);
            break;
        case TA_WIRE_BYTES:
            if (join == NULL) {
                ta_cbor_head(writer, TA_CBOR_BYTES, value->bytes.length);
                ta_write(writer, value->bytes);
                break;
            }
            size_t length;
            if (!ta_wire_join_size(value->bytes, join, &length)) {
                writer->failed = true;
                break;
            }
            ta_cbor_head(writer, TA_CBOR_BYTES, length);
            for (uint32_t index = 0; index < join->count && !writer->failed; ++index) {
                if (index != 0) ta_write(writer, value->bytes);
                ta_write(writer, join->parts[index]);
            }
            break;
        default: writer->failed = true;
    }
}

void ta_wire_prefix(ta_writer *writer, const ta_wire_head *head)
{
    ta_cbor_head(writer, TA_CBOR_ARRAY, head->fields);
    ta_cbor_head(writer, TA_CBOR_UNSIGNED, head->kind);
    if (head->id != 0) ta_cbor_head(writer, TA_CBOR_UNSIGNED, head->id);
}

bool ta_wire_write_request(ta_buffer *output, const ta_wire_request *request, const ta_wire_join *join)
{
    output->length = 0;
    bool notification = request->protocol == 2 && request->kind == TA_WIRE_NOTIFICATION;
    if (request->argument_count > 1 || (request->id == 0) != notification) return false;
    ta_writer writer = {output, false};
    ta_wire_prefix(&writer, &(ta_wire_head){
        .fields = notification ? 3 : 4,
        .kind = request->protocol == 2 ? request->kind : TA_HOST_PROTOCOL_VERSION,
        .id = request->id,
    });
    ta_cbor_head(&writer, TA_CBOR_TEXT, request->method.length);
    ta_write(&writer, request->method);
    ta_cbor_head(&writer, TA_CBOR_ARRAY, request->argument_count);
    if (request->argument_count != 0) ta_wire_value_write(&writer, &request->argument, join);
    if (writer.failed) output->length = 0;
    return !writer.failed;
}

bool ta_wire_write_reply(ta_buffer *output, const ta_wire_reply *reply)
{
    output->length = 0;
    if (reply->id == 0) return false;
    ta_writer writer = {output, false};
    ta_wire_prefix(&writer, &(ta_wire_head){3, TA_HOST_PROTOCOL_VERSION, reply->id});
    ta_wire_value_write(&writer, &reply->value, NULL);
    if (writer.failed) output->length = 0;
    return !writer.failed;
}

static bool ta_cbor_read_bytes(ta_bytes *input, size_t width, uint64_t *value)
{
    if (width > input->length) return false;
    *value = 0;
    for (size_t index = 0; index < width; ++index)
        *value = (*value << 8) | input->data[index];
    input->data += width;
    input->length -= width;
    return true;
}

bool ta_cbor_read_head(ta_bytes *input, uint8_t major, uint64_t *length)
{
    uint64_t head;
    if (!ta_cbor_read_bytes(input, 1, &head) || (head >> 5) != major) return false;
    uint64_t code = head & 31;
    if (code < 24) {
        *length = code;
        return true;
    }
    if (code > 27 || !ta_cbor_read_bytes(input, (size_t)1 << (code - 24), length)) return false;
    static const uint64_t minimum[] = {24, 256, UINT64_C(65536), UINT64_C(4294967296)};
    return *length >= minimum[code - 24];
}

bool ta_cbor_read_span(ta_bytes *input, uint8_t major, ta_bytes *value)
{
    uint64_t length;
    if (!ta_cbor_read_head(input, major, &length) || length > input->length) return false;
    *value = (ta_bytes){input->data, (size_t)length};
    input->data += (size_t)length;
    input->length -= (size_t)length;
    return true;
}

bool ta_wire_value_read(ta_bytes *input, ta_wire_value *value)
{
    if (input->length == 0) return false;
    uint8_t major = (uint8_t)(input->data[0] >> 5);
    if (major == TA_CBOR_UNSIGNED || major == TA_CBOR_NEGATIVE) {
        uint64_t magnitude;
        uint64_t limit = UINT64_C(9007199254740991) - (major == TA_CBOR_NEGATIVE ? 1u : 0u);
        if (!ta_cbor_read_head(input, major, &magnitude) || magnitude > limit) return false;
        *value = (ta_wire_value){
            .kind = TA_WIRE_NUMBER,
            .number = major == TA_CBOR_UNSIGNED ? (double)magnitude : -1.0 - (double)magnitude,
        };
        return true;
    }
    if (major == TA_CBOR_TAG) {
        uint64_t tag;
        if (!ta_cbor_read_head(input, TA_CBOR_TAG, &tag) ||
            (tag != TA_CBOR_POSITIVE_BIGNUM && tag != TA_CBOR_NEGATIVE_BIGNUM)) return false;
        *value = (ta_wire_value){
            .kind = tag == TA_CBOR_POSITIVE_BIGNUM ? TA_WIRE_BIGINT_POSITIVE : TA_WIRE_BIGINT_NEGATIVE,
        };
        return ta_cbor_read_span(input, TA_CBOR_BYTES, &value->bytes) &&
            (value->bytes.length == 0 || value->bytes.data[0] != 0);
    }
    if (input->data[0] == TA_CBOR_NULL) {
        *value = (ta_wire_value){.kind = TA_WIRE_NULL};
        ++input->data;
        --input->length;
        return true;
    }
    if (input->data[0] == TA_CBOR_FLOAT64) {
        ++input->data;
        --input->length;
        uint64_t bits;
        if (!ta_cbor_read_bytes(input, 8, &bits)) return false;
        *value = (ta_wire_value){.kind = TA_WIRE_NUMBER};
        ta_copy(&value->number, &bits, sizeof bits);
        return true;
    }
    if (major == TA_CBOR_TEXT) {
        *value = (ta_wire_value){.kind = TA_WIRE_TEXT};
        return ta_cbor_read_span(input, TA_CBOR_TEXT, &value->bytes);
    }
    *value = (ta_wire_value){.kind = TA_WIRE_BYTES};
    return ta_cbor_read_span(input, TA_CBOR_BYTES, &value->bytes);
}

bool ta_wire_read_prefix(ta_bytes *input, uint32_t fields, uint64_t *id)
{
    uint64_t count, version;
    return input->data != NULL && ta_cbor_read_head(input, TA_CBOR_ARRAY, &count) && count == fields &&
        ta_cbor_read_head(input, TA_CBOR_UNSIGNED, &version) && version == TA_HOST_PROTOCOL_VERSION &&
        ta_cbor_read_head(input, TA_CBOR_UNSIGNED, id) && *id != 0;
}

bool ta_wire_read_reply_head(ta_bytes *input, uint64_t *id, bool *thrown)
{
    uint64_t count, kind;
    if (input->data == NULL || !ta_cbor_read_head(input, TA_CBOR_ARRAY, &count) || count != 3 ||
        !ta_cbor_read_head(input, TA_CBOR_UNSIGNED, &kind) ||
        (kind != TA_HOST_PROTOCOL_VERSION && kind != TA_WIRE_THROWN) ||
        !ta_cbor_read_head(input, TA_CBOR_UNSIGNED, id) || *id == 0) return false;
    *thrown = kind == TA_WIRE_THROWN;
    return true;
}

bool ta_wire_read_request(ta_bytes input, ta_wire_request *request)
{
    uint64_t count;
    if (!ta_wire_read_prefix(&input, 4, &request->id) ||
        !ta_cbor_read_span(&input, TA_CBOR_TEXT, &request->method) ||
        !ta_cbor_read_head(&input, TA_CBOR_ARRAY, &count) || count > 1)
        return false;
    request->argument_count = (uint32_t)count;
    request->argument = (ta_wire_value){0};
    return (count == 0 || ta_wire_value_read(&input, &request->argument)) && input.length == 0;
}

bool ta_wire_read_reply(ta_bytes input, ta_wire_reply *reply)
{
    return ta_wire_read_prefix(&input, 3, &reply->id) && ta_wire_value_read(&input, &reply->value) &&
        input.length == 0;
}

bool ta_cbor_skip(ta_bytes *input)
{
    /* Items still to read: an array's elements, a map's keys and values, a tag's item. */
    uint64_t pending = 1;
    while (pending != 0) {
        --pending;
        if (input->length == 0) return false;
        uint8_t head = input->data[0];
        uint8_t major = (uint8_t)(head >> 5), code = head & 31;
        uint64_t argument;
        if (major == 7) {
            ++input->data;
            --input->length;
            /* false, true, null, undefined; then binary16, binary32 and binary64. */
            static const uint8_t widths[] = {[25] = 2, [26] = 4, [27] = 8};
            if (code >= 20 && code <= 23) continue;
            if (code < 25 || code > 27 || input->length < widths[code]) return false;
            input->data += widths[code];
            input->length -= widths[code];
            continue;
        }
        if (!ta_cbor_read_head(input, major, &argument)) return false;
        if (major == TA_CBOR_BYTES || major == TA_CBOR_TEXT) {
            if (argument > input->length) return false;
            input->data += (size_t)argument;
            input->length -= (size_t)argument;
        } else if (major == TA_CBOR_ARRAY || major == TA_CBOR_MAP) {
            /* Every item takes a byte at least: a count past the input is refused here. */
            uint64_t items = major == TA_CBOR_MAP ? argument * 2 : argument;
            if (argument > input->length || items > input->length) return false;
            pending += items;
        } else if (major == TA_CBOR_TAG) {
            ++pending;
        }
    }
    return true;
}

bool ta_wire_read_frame(ta_bytes input, ta_wire_frame *frame)
{
    uint64_t count, kind;
    *frame = (ta_wire_frame){0};
    if (input.data == NULL || !ta_cbor_read_head(&input, TA_CBOR_ARRAY, &count) ||
        !ta_cbor_read_head(&input, TA_CBOR_UNSIGNED, &kind) || kind >= TA_WIRE_KINDS) return false;
    const ta_wire_frame_rule *rule = &ta_wire_frame_rules[kind];
    if (count != rule->arity) return false;
    frame->kind = (uint32_t)kind;
    for (uint32_t index = 1; index < rule->arity; ++index) {
        const ta_wire_field_rule *field = &rule->fields[index];
        const uint8_t *start = input.data;
        uint64_t number;
        ta_bytes text;
        switch (field->cbor) {
            case TA_WIRE_CBOR_UNSIGNED:
                if (!ta_cbor_read_head(&input, TA_CBOR_UNSIGNED, &number) || number < field->least) return false;
                frame->id = number; /* The one unsigned past the kind is the id. */
                break;
            case TA_WIRE_CBOR_TEXT:
                if (!ta_cbor_read_span(&input, TA_CBOR_TEXT, &text) || text.length < field->least) return false;
                frame->method = text;
                break;
            case TA_WIRE_CBOR_ARRAY:
                if (input.length == 0 || input.data[0] >> 5 != TA_CBOR_ARRAY || !ta_cbor_skip(&input)) return false;
                frame->arguments = (ta_bytes){start, (size_t)(input.data - start)};
                break;
            default:
                if (!ta_cbor_skip(&input)) return false;
                frame->value = (ta_bytes){start, (size_t)(input.data - start)};
        }
    }
    return input.length == 0;
}
