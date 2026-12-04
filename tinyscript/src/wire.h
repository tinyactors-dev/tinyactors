#ifndef TA_TINYSCRIPT_WIRE_H
#define TA_TINYSCRIPT_WIRE_H

#include "internal.h"

enum { TA_WIRE_REPLY_BYTES = 20 };
/* A host reply's first field: the protocol version for a value the request returns, or
 * TA_WIRE_THROWN for an error it throws (d-thrown-reply). */
enum { TA_WIRE_THROWN = 2 };
enum { TA_WIRE_NULL, TA_WIRE_NUMBER, TA_WIRE_BYTES, TA_WIRE_BIGINT_POSITIVE, TA_WIRE_BIGINT_NEGATIVE, TA_WIRE_TEXT };

typedef struct {
    uint8_t kind;
    double number;
    ta_bytes bytes;
} ta_wire_value;

typedef struct {
    uint64_t id;
    ta_bytes method;
    uint32_t argument_count;
    ta_wire_value argument;
} ta_wire_request;

typedef struct {
    uint64_t id;
    ta_wire_value value;
} ta_wire_reply;

typedef struct {
    const ta_bytes *parts;
    uint32_t count;
} ta_wire_join;

enum { TA_CBOR_UNSIGNED = 0, TA_CBOR_NEGATIVE = 1, TA_CBOR_BYTES = 2, TA_CBOR_TEXT = 3, TA_CBOR_ARRAY = 4, TA_CBOR_MAP = 5, TA_CBOR_TAG = 6,
       TA_CBOR_POSITIVE_BIGNUM = 2, TA_CBOR_NEGATIVE_BIGNUM = 3,
       TA_CBOR_NULL = 0xf6, TA_CBOR_FLOAT64 = 0xfb };

void ta_cbor_head(ta_writer *writer, uint8_t major, uint64_t value);
bool ta_cbor_read_head(ta_bytes *input, uint8_t major, uint64_t *length);
bool ta_cbor_read_span(ta_bytes *input, uint8_t major, ta_bytes *value);
void ta_wire_value_write(ta_writer *writer, const ta_wire_value *value, const ta_wire_join *join);
bool ta_wire_value_read(ta_bytes *input, ta_wire_value *value);

void ta_wire_prefix(ta_writer *writer, uint32_t fields, uint64_t id);
bool ta_wire_read_prefix(ta_bytes *input, uint32_t fields, uint64_t *id);
bool ta_wire_write_request(ta_buffer *output, const ta_wire_request *request, const ta_wire_join *join);
bool ta_wire_read_request(ta_bytes input, ta_wire_request *request);
bool ta_wire_write_reply(ta_buffer *output, const ta_wire_reply *reply);
bool ta_wire_read_reply(ta_bytes input, ta_wire_reply *reply);
/* Reads [version, id, ...] or [TA_WIRE_THROWN, id, ...] up to the reply's value. */
bool ta_wire_read_reply_head(ta_bytes *input, uint64_t *id, bool *thrown);

#endif
