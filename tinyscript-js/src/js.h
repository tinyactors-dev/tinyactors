/*
 * Internal declarations shared between src/js.c and src/compile.c /
 * src/no-compile.c. Uses only tinyscript's public header (tinyscript.h).
 */
#ifndef TA_TINYSCRIPT_JS_H
#define TA_TINYSCRIPT_JS_H

#include "tinyscript.h"

#define TS_JS __attribute__((visibility("default")))

typedef struct {
    uint8_t *data;
    size_t length;
    size_t capacity;
} ts_bytes_buffer;

void *ts_js_alloc(size_t size, size_t alignment);
void ts_js_free(void *pointer, size_t size);
void ts_js_copy(uint8_t *destination, const uint8_t *source, size_t length);
int ts_js_reserve(ts_bytes_buffer *buffer, size_t need);
uint8_t *ts_js_scratch_data(void);
size_t ts_js_scratch_capacity(void);
ts_bytes_buffer *ts_js_output_buffer(void);
uint32_t *ts_js_info_words(void);
void ts_js_set_diagnostic(ta_tinyscript_status status, const ta_tinyscript_diagnostic *diagnostic);
uint32_t ts_js_has_compiler(void);

#endif
