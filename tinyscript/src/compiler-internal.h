/* Private compiler interface: the reader, programs, function bodies, expressions and the functions
 * compiler modules share. */
#ifndef TA_TINYSCRIPT_COMPILER_INTERNAL_H
#define TA_TINYSCRIPT_COMPILER_INTERNAL_H

#include "internal.h"
#include "bigint.h"
#include "number.h"
#include "instructions.inc"
#include "array-visitors.inc"

typedef struct {
    ta_compilation *compilation;
    const ta_tokens *source;
    uint32_t source_index;
    uint32_t position;
} ta_reader;


/* reader.c */
ta_token ta_peek(const ta_reader *reader);
bool ta_is(ta_token token, const char *spelling);
bool ta_take(ta_reader *reader, const char *spelling);
bool ta_error(ta_reader *reader, const char *message);
bool ta_expect(ta_reader *reader, const char *spelling);
bool ta_identifier(ta_reader *reader, ta_bytes *name);
bool ta_collection_types(ta_reader *reader, bool map);
const ta_ts_declaration *ta_type_name_lookup(const ta_tokens *source, const ta_token *type, bool *ambiguous);
void ta_skip_type_span(ta_reader *reader, unsigned kind);
uint32_t ta_token_at_byte(const ta_reader *reader, uint32_t offset);

/* hints.c */
const ta_tinyscript_record_layout *ta_host_layout(const ta_reader *reader, ta_bytes function_name, ta_bytes binding);
int32_t ta_host_slot(const ta_tinyscript_record_layout *layout, ta_bytes field);
const ta_token *ta_nested_shape(const ta_reader *reader, const ta_token *field);
int32_t ta_shape_slot(const ta_tokens *source, const ta_token *shape, ta_token field, const ta_token **member);
uint8_t ta_annotation(ta_reader *reader, uint8_t fallback, bool *arguments);
const ta_token *ta_declared_shape(const ta_reader *reader, uint32_t colon, uint8_t type);
uint8_t ta_parameter_type(ta_reader *reader, ta_function *function, unsigned index,
                                 uint8_t fallback, bool *arguments);
bool ta_line_break(const ta_reader *reader);
bool ta_same_line_after(const ta_reader *reader);
bool ta_end_statement(ta_reader *reader);
bool ta_signature(ta_reader *reader, ta_function *function);

#endif
