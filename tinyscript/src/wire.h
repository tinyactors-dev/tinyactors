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

/* A request the engine writes: version 1's [1, id, method, args] (protocol 0 or 1), or version 2's
 * frame of that kind (protocol 2): [kind, id, method, args], or [4, method, args] for a notification. */
typedef struct {
    uint64_t id;
    ta_bytes method;
    uint32_t argument_count;
    ta_wire_value argument;
    uint8_t protocol, kind;
} ta_wire_request;

typedef struct {
    uint64_t id;
    ta_wire_value value;
} ta_wire_reply;

typedef struct {
    const ta_bytes *parts;
    uint32_t count;
} ta_wire_join;

/* Host protocol v2's shared type: a SharedArrayBuffer's block id (d-shared-memory). */
enum { TA_CBOR_TAG_SHARED = 42000 };
enum { TA_CBOR_UNSIGNED = 0, TA_CBOR_NEGATIVE = 1, TA_CBOR_BYTES = 2, TA_CBOR_TEXT = 3, TA_CBOR_ARRAY = 4, TA_CBOR_MAP = 5, TA_CBOR_TAG = 6,
       TA_CBOR_POSITIVE_BIGNUM = 2, TA_CBOR_NEGATIVE_BIGNUM = 3,
       TA_CBOR_NULL = 0xf6, TA_CBOR_UNDEFINED = 0xf7, TA_CBOR_FLOAT64 = 0xfb };

void ta_cbor_head(ta_writer *writer, uint8_t major, uint64_t value);
bool ta_cbor_read_head(ta_bytes *input, uint8_t major, uint64_t *length);
bool ta_cbor_read_span(ta_bytes *input, uint8_t major, ta_bytes *value);
void ta_wire_value_write(ta_writer *writer, const ta_wire_value *value, const ta_wire_join *join);
bool ta_wire_value_read(ta_bytes *input, ta_wire_value *value);

/* A frame's array head, its slot 0 and, unless id is 0 (a version 2 notification), its id. */
typedef struct { uint32_t fields; uint64_t kind, id; } ta_wire_head;
void ta_wire_prefix(ta_writer *writer, const ta_wire_head *head);
bool ta_wire_read_prefix(ta_bytes *input, uint32_t fields, uint64_t *id);
bool ta_wire_write_request(ta_buffer *output, const ta_wire_request *request, const ta_wire_join *join);
bool ta_wire_read_request(ta_bytes input, ta_wire_request *request);
bool ta_wire_write_reply(ta_buffer *output, const ta_wire_reply *reply);
bool ta_wire_read_reply(ta_bytes input, ta_wire_reply *reply);
/* Reads [version, id, ...] or [TA_WIRE_THROWN, id, ...] up to the reply's value. */
bool ta_wire_read_reply_head(ta_bytes *input, uint64_t *id, bool *thrown);

#include "host-protocol.inc"

/* A version 2 frame as ta_wire_read_frame found it: its kind, its id (0 for a notification), and
 * the spans of its method's text, its arguments' array item and its value item (each empty when
 * the kind has none). */
typedef struct {
    uint32_t kind;
    uint64_t id;
    ta_bytes method, arguments, value;
} ta_wire_frame;

/* Skips one well-formed CBOR item: definite lengths, minimal heads, no break, no reserved simple
 * value; nesting is counted, not recursed. Text is not checked for UTF-8 nor maps for duplicate
 * keys: that is the import's. */
bool ta_cbor_skip(ta_bytes *input);
/* Reads one version 2 frame: checks its kind, its arity and each field against the rules the
 * protocol's specification gives (host-protocol.inc), and that nothing follows it, before anything
 * else reads it. */
bool ta_wire_read_frame(ta_bytes input, ta_wire_frame *frame);

#endif
