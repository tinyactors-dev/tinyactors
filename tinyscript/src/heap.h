#ifndef TA_TINYSCRIPT_HEAP_H
#define TA_TINYSCRIPT_HEAP_H

#include "bigint.h"
#include "collection.h"

enum { TA_OBJECT_TAG_TEXT = 13, TA_ERROR_TEXT = 18, TA_BOXED_PRIMITIVE_TEXT = 19 };

typedef struct {
    ta_buffer *storage;
    size_t length;
} ta_string_prefix;

typedef struct {
    ta_ordered_table elements;
    ta_binary64 prototype; /* Zero uses the realm's intrinsic Array.prototype. */
    uint32_t length;
    bool nonextensible, length_read_only, has_own_accessors, descriptor_log;
    uint32_t concat_high; /* Private result may exceed Array length before concat finishes. */
} ta_array;

typedef struct {
    ta_table_cursor table;
    uint64_t current;
    double receiver;
    uint64_t index;
    uint8_t source, mode;
    bool done, array_like;
    uint32_t properties; /* Own descriptors and prototype after exposure as a guest object. */
} ta_iterator;

enum { TA_INLINE_FIELDS = 2, TA_RECORD_TABLE = TA_INLINE_FIELDS + 1, TA_RECORD_SHAPED, TA_SHAPE_INLINE = 6, TA_SHAPE_FIELDS = TA_LITERAL_FIELDS, TA_LAYOUT_BUCKETS = 32 };

/* Shared layouts contain only immutable image-backed string keys. The
 * object's own values and its prototype remain independent of the layout. */
typedef struct {
    uint32_t identity, parent, count, bucket_next;
    ta_key keys[];
} ta_record_shape;

typedef struct ta_record {
    ta_binary64 prototype;
    union {
        ta_map_pair fields[TA_INLINE_FIELDS];
        struct { const ta_record_shape *shape; uint64_t values[TA_SHAPE_INLINE]; uint64_t *overflow; } compact;
        ta_ordered_table properties;
    };
    uint32_t identity;
    uint8_t field_count;
    bool string_indices, nonextensible, has_own_accessors;
} ta_record;

/* Slots beyond the inline prefix share one geometrically grown allocation.
 * The layout determines the capacity so an instance needs no length header. */
static inline uint32_t ta_overflow_capacity(uint32_t count)
{
    if (count <= TA_SHAPE_INLINE) return 0;
    uint32_t capacity = 8;
    while (capacity < count - TA_SHAPE_INLINE) capacity *= 2;
    return capacity;
}

static inline uint64_t ta_field_value(const ta_record *r, uint32_t index)
{
    return index < TA_SHAPE_INLINE ? r->compact.values[index] : r->compact.overflow[index - TA_SHAPE_INLINE];
}

static inline uint64_t *ta_field_address(ta_record *r, uint32_t index)
{
    return index < TA_SHAPE_INLINE ? &r->compact.values[index] : &r->compact.overflow[index - TA_SHAPE_INLINE];
}

/* Only wrapper objects pay for an internal primitive slot. The ordinary
 * prefix supports the same property and prototype operations as records. */
typedef struct { ta_record ordinary; ta_binary64 primitive; } ta_boxed_record;

/* Index properties are views into the original UTF-16 backing. Image and
 * managed strings borrow it. Immediate characters retain up to two units. */
typedef struct {
    ta_boxed_record boxed;
    ta_bytes units;
    uint8_t immediate[4];
} ta_string_box;

typedef struct { uint64_t description; bool registered; } ta_symbol;

typedef struct {
    uint32_t function, capacity, count, properties;
    uint32_t cells[];
} ta_closure;

typedef struct {
    ta_binary64 target, receiver;
    uint32_t properties, count;
    ta_binary64 arguments[];
} ta_bound_function;

typedef struct { ta_binary64 get, set; } ta_accessor_descriptor;

typedef enum { TA_OBJECT_BIGINT, TA_OBJECT_STRING, TA_OBJECT_TABLE, TA_OBJECT_ARRAY, TA_OBJECT_ITERATOR, TA_OBJECT_SYMBOL, TA_OBJECT_RECORD, TA_OBJECT_CELL, TA_OBJECT_CLOSURE, TA_OBJECT_WEAK_REF, TA_OBJECT_LAYOUT, TA_OBJECT_BOUND_FUNCTION, TA_OBJECT_ACCESSOR, TA_OBJECT_FREE } ta_object_kind;

typedef struct {
    uint8_t kind;
    bool nonextensible;
    uint32_t kept_next; /* Zero when absent from the job keep-alive list, UINT32_MAX at its tail. */
    union {
        const ta_bigint *bigint;
        ta_record_shape *shape;
        ta_accessor_descriptor accessor;
        ta_string_prefix string;
        ta_ordered_table *table;
        ta_array *array;
        ta_iterator *iterator;
        ta_symbol symbol;
        struct { ta_record *record; uint32_t regexp; bool error, boxed; } ordinary;
        ta_closure *closure;
        ta_bound_function *bound;
        uint64_t cell;
        uint64_t weak_target;
        uint32_t next_free;
    } value;
} ta_object;

/* Handles count down from end, starting at one. Only the occupied payload
 * prefix moves. No collector operation calls guest code. */
typedef struct {
    ta_arena payload;
    ta_object *end;
    uint32_t count, free_head;
    ta_record *root;
    ta_ordered_table *symbols;
} ta_heap;

typedef struct {
    ta_heap heap;
    ta_arena scratch;
    uint8_t *marked;
    uint32_t *live;
    uint32_t count;
} ta_heap_trace;

/* Zero denotes an image-resident identity or an empty weak reference. */
static inline uint32_t ta_weak_id(uint8_t kind, int32_t reference)
{
    if (kind == TA_NATIVE || kind == TA_VOID || (kind == TA_SYMBOL && reference < 0)) return 0;
    if (kind == TA_FUNCTION) return reference < 0 ? 0u - (uint32_t)reference : 0;
    return (uint32_t)reference;
}

bool ta_heap_begin(ta_heap_trace *trace, ta_heap heap, ta_buffer scratch);
void ta_heap_root(ta_heap_trace *trace, ta_binary64 word);
bool ta_heap_compact(ta_heap_trace *trace);

#endif
