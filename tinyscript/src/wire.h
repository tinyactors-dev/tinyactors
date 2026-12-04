#ifndef TA_TINYSCRIPT_WIRE_H
#define TA_TINYSCRIPT_WIRE_H

#include "internal.h"

enum { TA_WIRE_REPLY_BYTES = 20 };
enum { TA_WIRE_NULL, TA_WIRE_NUMBER, TA_WIRE_BYTES, TA_WIRE_BIGINT_POSITIVE, TA_WIRE_BIGINT_NEGATIVE };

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

bool ta_wire_write_request(ta_buffer *output, const ta_wire_request *request, const ta_wire_join *join);
bool ta_wire_read_request(ta_bytes input, ta_wire_request *request);
bool ta_wire_write_reply(ta_buffer *output, const ta_wire_reply *reply);
bool ta_wire_read_reply(ta_bytes input, ta_wire_reply *reply);

#endif
