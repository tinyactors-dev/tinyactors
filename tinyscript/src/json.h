#ifndef TA_TINYSCRIPT_JSON_H
#define TA_TINYSCRIPT_JSON_H

#include "internal.h"

typedef enum {
    TA_JSON_INVALID, TA_JSON_END, TA_JSON_OBJECT, TA_JSON_ARRAY, TA_JSON_CLOSE_OBJECT, TA_JSON_CLOSE_ARRAY,
    TA_JSON_COLON, TA_JSON_COMMA, TA_JSON_TEXT, TA_JSON_NUMBER, TA_JSON_TRUE, TA_JSON_FALSE, TA_JSON_NULL
} ta_json_kind;

typedef struct {
    ta_json_kind kind;
    ta_bytes text; /* The source's contents, without quotes for a string. */
    size_t decoded_bytes; /* Of a UTF-16LE string's units, unescaped. */
} ta_json_token;

typedef struct {
    ta_bytes source;
    size_t position;
    uint8_t width; /* 2: the source is UTF-16LE units; 1: UTF-8 bytes. */
} ta_json_reader;

ta_json_token ta_json_next(ta_json_reader *reader);
/* The value that starts at the reader, passed. */
void ta_json_skip(ta_json_reader *reader);
/* Whether the reader's rest is one JSON text (ECMA-404): what JSON.parse accepts. open is the
 * caller's stack of open containers, a byte for each unit of the text and one more. */
bool ta_json_valid(ta_json_reader reader, uint8_t *open);
/* Decode an already validated text token into exactly decoded_bytes. */
void ta_json_unescape(const ta_json_token *token, uint8_t *output);

typedef struct { ta_arena *arena; ta_buffer text; } ta_json_output;
bool ta_json_units(ta_json_output *out, ta_bytes text);
bool ta_json_ascii(ta_json_output *out, ta_bytes text);
bool ta_json_quote(ta_json_output *out, ta_bytes text);
/* UTF-8 text quoted as ta_json_quote quotes units: bytes past ASCII are written as they are. */
void ta_json_quote_utf8(ta_writer *out, ta_bytes text);

#endif
