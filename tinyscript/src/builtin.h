/* The interface built-ins are written against: allocation, handles, the object model (records,
 * shapes, arrays, properties), strings, errors and the intrinsics by id, with the helpers the run
 * loop and the built-ins inline. A built-in module includes this header and no other runtime
 * header: the executor (ta_tinyscript_executor, the run state of the session it runs) is opaque
 * here, so the run loop, the heap and the session layout behind these declarations can change
 * without touching a built-in.
 *
 * The contract.
 *
 * - Values are ta_binary64 words: a Number, or a tag (ta_tag_kind) and a 32-bit reference. An
 *   object reference is a handle id, never a pointer. Positive function references name image
 *   table slots, negative ones heap closures (ta_closure_at, ta_bound_at).
 *
 * - Handles are stable; payloads are not. ta_*_at turn a handle into a pointer to its payload,
 *   or NULL when the handle is not of that kind. A pointer stays valid only until control returns
 *   to the run loop: the collector compacts and the heap may move or grow between operations,
 *   never during one, and nothing a built-in calls collects. Across a guest call (an accessor, a
 *   callback: ta_enter_accessor, ta_set_plan) keep objects as values on the value stack, never as
 *   C pointers or bare ids, since the stack is what the collector traces.
 *
 * - Allocation: ta_store_object gives a payload a handle and pushes its reference; payload memory
 *   comes from ta_heap_arena. Out of memory is TA_TINYSCRIPT_LIMIT (ta_runtime_error) and the
 *   operation fails; the guest sees no partial object. IDs below ta_handle_bound index side
 *   tables (a visited bitmap).
 *
 * - The value stack belongs to the executor that runs the invocation: ta_push, ta_push_slot,
 *   ta_pop, ta_peek, ta_drop, ta_stack_depth. A built-in consumes its arguments and pushes its
 *   result; it never keeps a pointer into the stack across a push.
 *
 * - Errors: ta_runtime_error ends the invocation with a status (TRAP for a malformed image, LIMIT
 *   for memory, UNSUPPORTED); ta_language_error throws a guest error of a kind with a message
 *   when control returns to the run loop. Both return false, which a built-in returns at once.
 *
 * - Intrinsics by id (TA_WELL_KNOWN_*): Object.prototype is ta_object_prototype (after
 *   ta_ensure_root); every other intrinsic object is ta_well_known_id. ta_build_intrinsics makes
 *   them once per module, at prepare, in the image heap (image.c), whose handles are at or above
 *   TA_IMAGE_BASE and which every session of the module shares; a built-in that makes another
 *   records it with ta_set_well_known. An image handle names an object of that read-only heap:
 *   read its payload through ta_*_at, and
 *   change it only through a pointer from ta_writable_record or ta_writable_array, which may copy
 *   it into the session's heap first (and fail with LIMIT). The same holds for every record and
 *   array a built-in did not create in the same operation; ta_record_at, ta_array_at and
 *   ta_object_prototype give const pointers, so the compiler finds each change. One it did create
 *   it fills through ta_new_record_at or ta_new_array_at.
 *
 * - Properties go through the object model (ta_record_put, ta_put_data_field, ta_hidden_field,
 *   ta_chain_lookup, ...); a write that makes a field read-only or an accessor calls
 *   ta_note_read_only_field or ta_note_guest_accessor, so the run loop's caches stay right. */
#ifndef TA_TINYSCRIPT_BUILTIN_H
#define TA_TINYSCRIPT_BUILTIN_H

#include "scalar.h"
#include "internal.h"
#include "instructions.inc"
#include "wire.h"
#include "bigint.h"
#include "collection.h"
#include "number.h"
#include "json.h"

enum { TA_VALUE_DEPTH = 4096 };

/* The object model. */

enum { TA_OBJECT_TAG_TEXT = 13, TA_ERROR_TEXT = 18, TA_BOXED_PRIMITIVE_TEXT = 19 };

/* Per-handle flags held in ta_object's padding bytes (keeps sizeof(ta_object) == 24). */
enum { TA_OBJECT_FLAT = 1u };

typedef struct {
    union {
        ta_buffer *storage;
        uint8_t *data;
    };
    uint32_t length;
    uint32_t hash; /* Lazy nonzero key hash (0 when uncomputed). */
} ta_string_prefix;

_Static_assert(sizeof(ta_string_prefix) == 8 + sizeof(void *), "ta_string_prefix stays 16 bytes on a 64-bit target");

/* An Array's own properties but its length. Dense, elements 0..count-1 are values, in room for
 * capacity, and sparse is NULL. Its first hole, other key or element with attributes of its own
 * moves every one of them to sparse, a mapped table of the array's own (ta_array_store), and
 * values, count and capacity are zero from then on. */
typedef struct {
    uint64_t *values;
    ta_ordered_table *sparse;
    ta_binary64 prototype; /* Zero uses the realm's intrinsic Array.prototype. */
    uint32_t count, capacity;
    uint32_t length;
    uint32_t concat_high; /* Private result may exceed Array length before concat finishes. */
    bool nonextensible, length_read_only, has_own_accessors, descriptor_log;
    /* Some object's prototype, or may be (ta_mark_prototype): a change of its elements moves
     * field_epoch, since an object that inherits them may have cached an answer. */
    bool is_prototype;
} ta_array;
_Static_assert(sizeof(void *) != 8 || sizeof(ta_array) == 48, "a dense array's header is 48 bytes");

/* array_like: the iterator reads its receiver through Get, an array-like's, or a RegExp String
 * Iterator's matcher (source TA_REGEXPSTRING), so the steps of arrays, strings, maps and sets test
 * nothing for it. That iterator keeps its string in receiver, its matcher's tagged word in index and
 * its ta_regexp_string bits in table.hint. */
typedef struct {
    ta_table_cursor table;
    uint64_t current;
    double receiver;
    uint64_t index;
    uint8_t source, mode;
    bool done, array_like;
    uint32_t properties; /* Own descriptors and prototype after exposure as a guest object. */
} ta_iterator;

enum ta_regexp_string { TA_REGEXP_STRING_GLOBAL = 1, TA_REGEXP_STRING_UNICODE = 2, TA_REGEXP_STRING_LAST = 4 };

enum { TA_INLINE_FIELDS = 2, TA_RECORD_TABLE = TA_INLINE_FIELDS + 1, TA_RECORD_SHAPED, TA_SHAPE_INLINE = 4, TA_SHAPE_FIELDS = TA_LITERAL_FIELDS, TA_LAYOUT_BUCKETS = 32 };

/* Shared layouts contain only immutable image-backed string keys and private names. The
 * object's own values and its prototype remain independent of the layout. */
typedef struct {
    uint32_t identity, parent, count, bucket_next, list_next;
    ta_key keys[];
} ta_record_shape;

/* A literal layout's identity carries TA_LITERAL_LAYOUT_FLAG: every session of the program shares
 * its shape, whereas a session's own layouts take identities another session's take too. */
static const uint32_t TA_LITERAL_LAYOUT_FLAG = UINT32_C(0x80000000);

static inline bool ta_literal_layout(uint32_t identity)
{
    return (identity & TA_LITERAL_LAYOUT_FLAG) != 0;
}

/* A record's own properties, by field_count: one pair inline; two in a block of their own
 * (ta_record_pairs); TA_RECORD_SHAPED, a shared layout's values, past TA_SHAPE_INLINE in overflow;
 * TA_RECORD_TABLE, a table of its own. */
typedef struct ta_record {
    ta_binary64 prototype;
    union {
        ta_map_pair pair;
        ta_map_pair *pairs;
        struct { const ta_record_shape *shape; uint64_t values[TA_SHAPE_INLINE]; uint64_t *overflow; } compact;
        ta_ordered_table *table;
    };
    uint32_t identity;
    uint8_t field_count;
    uint8_t indices; /* TA_INDICES_*: the exotic integer indices of a String or a typed array object. */
    bool nonextensible : 1, has_own_accessors : 1, builtin_namespace : 1, is_prototype : 1;
} ta_record;
_Static_assert(sizeof(void *) != 8 || sizeof(ta_record) == 64, "a record is 64 bytes");

/* The pairs of a record of at most TA_INLINE_FIELDS: its inline one, or its block of two. */
static inline ta_map_pair *ta_record_pairs(const ta_record *r)
{
    return r->field_count == 1 ? (ta_map_pair *)(uintptr_t)&r->pair : r->pairs;
}

/* BYTES: a typed array of Numbers; BIGINT: one of BigInts (BigInt64Array, BigUint64Array), whose
 * element read makes a BigInt, so only a reader that may allocate claims it (ta_exotic_index does not). */
enum { TA_INDICES_NONE, TA_INDICES_STRING, TA_INDICES_BYTES, TA_INDICES_BIGINT };

/* Whether a record is a typed array, of either content type. */
static inline bool ta_typed_indices(const ta_record *r)
{
    return r->indices >= TA_INDICES_BYTES;
}

/* Whether a key is a CanonicalNumericIndexString's (7.1.21): a Number key, which ToPropertyKey made of
 * a canonical numeric string, or the string "-0". A typed array answers such a key itself. */
static inline bool ta_numeric_key(const ta_key *key)
{
    return key->type == TA_NUMBER || (key->type == TA_STRING && !key->tail.length &&
        key->bits == ((uint64_t)4 << 32 | (uint64_t)'0' << 16 | '-'));
}

/* Slots beyond the inline prefix share one geometrically grown allocation.
 * The layout determines the capacity so an instance needs no length header. */
static inline uint32_t ta_overflow_capacity(uint32_t count)
{
    if (count <= TA_SHAPE_INLINE) return 0;
    uint32_t capacity = 2;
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

/* A generator object's suspended frame (ECMA-262 27.5.3): the function, where it resumes, and its
 * locals followed by its slice of the value stack. Its slots hold raw lanes as a frame's do, so the
 * collector reads them as it reads a frame (ta_heap_root). */
typedef struct {
    uint32_t function, position, local_count, value_count, capacity;
    /* A generator function compiled at run time (linked.c): its closure's reference, whose image
     * holds the function and is kept by it; 0 for the program's. In the padding before the slots,
     * so a frame is no larger. */
    int32_t linked;
    ta_binary64 slots[];
} ta_generator_frame;
/* A ta_generator_frame's linked when its function is the built-ins' bytecode's (d-bc-builtins): no
 * closure reference is this, and the static module needs no closure to keep it. */
enum { TA_GENERATOR_BUILTINS = INT32_MAX };
_Static_assert(sizeof(ta_generator_frame) == 24, "a generator frame's linked closure fits in its padding");

/* An async generator's state and 1-slot fast request queue (27.6.3): the common 1-in-flight case
 * avoids allocating or mutating any guest array; extra concurrent requests overflow into queue
 * (a guest array of 3-slot entries: kind, value, promise). */
typedef struct {
    ta_binary64 head_value, head_promise, inner;
    uint32_t queue, queue_head;
    uint8_t head_kind, purpose, flags;
} ta_async_generator_state;

enum { TA_AGEN_HAS_HEAD = 1, TA_AGEN_RUNNING = 2, TA_AGEN_COMPLETED = 4, TA_AGEN_STARTED = 8 };
enum { TA_GEN_DELEGATED = 1, TA_GEN_THREW = 2 };

/* A generator object: an ordinary object, and its frame while it is suspended (NULL otherwise).
 * depth is the frame's index on the executor's stack while it runs. An async generator's async_state
 * holds its queue and driver state (27.6.3), NULL for any other generator. */
typedef struct {
    ta_record ordinary;
    ta_generator_frame *frame;
    ta_async_generator_state *async_state;
    uint8_t state, flags;
    uint16_t depth;
} ta_generator_record;

enum { TA_GENERATOR_SUSPENDED_START, TA_GENERATOR_SUSPENDED_YIELD, TA_GENERATOR_EXECUTING, TA_GENERATOR_COMPLETED };

/* An ordinary object's brand (its builtinTag or its internal slots). */
/* TA_BRAND_REGEXP marks a RegExp made at run time, whose regexp field names its entry. The brands
 * from TA_BRAND_GENERATOR on hold references the collector traces, but for TA_BRAND_DATE: a Date is a
 * boxed record whose primitive is its time value, a Number, and for TA_BRAND_COLLECTION: an instance
 * of a subclass of Map, Set, WeakMap, WeakSet or WeakRef is a boxed record whose primitive is the
 * collection, which the collection's methods take in its place (ta_collection_value). A
 * TA_BRAND_UINT8ARRAY record is a ta_byte_box, which holds its bytes' store and its ArrayBuffer; a
 * TA_BRAND_ARRAYBUFFER record a ta_buffer_box, which holds the store; a TA_BRAND_DATAVIEW record a
 * ta_data_view_box, which holds its ArrayBuffer. A TA_BRAND_DOMEXCEPTION
 * record is a ta_exception_box. A TA_BRAND_TEXTENCODER record is a plain ta_record, a
 * TA_BRAND_TEXTDECODER record a ta_decoder_box; neither holds a reference. A TA_BRAND_FINALIZATION
 * record is a boxed record whose primitive is the WeakMap of its unregister tokens. A TA_BRAND_URL
 * record is a ta_url_box, a TA_BRAND_URLSEARCHPARAMS record a ta_params_box; each holds two values.
 * A TA_BRAND_ITERATOR_HELPER record is a boxed record whose primitive is the array of its state
 * (ta_iterator_helper_slots), traced as any box's primitive is. A TA_BRAND_INTL record (builtin-intl.c)
 * is a boxed record whose primitive is the array of its internal slots, traced likewise. A
 * TA_BRAND_TEMPORAL record is a ta_temporal_box, which holds no reference. A TA_BRAND_DISPOSABLE or
 * TA_BRAND_ASYNC_DISPOSABLE record (disposable.c) is a boxed record whose primitive is the array of its resources, or undefined once
 * disposed, traced as any box's primitive is. A TA_BRAND_HEADERS record (builtin-fetch.c) is a boxed
 * record whose primitive is its header list, an array of strings, traced likewise. A
 * TA_BRAND_ABORTSIGNAL record (builtin-abort.c) is a boxed record whose primitive is the array of its
 * state: its listener list and its abort reason (undefined until aborted); a TA_BRAND_ABORTCONTROLLER
 * record one whose primitive is its signal. A
 * TA_BRAND_PAIRS_ITERATOR record (builtin-fetch.c) is a Headers or URLSearchParams iterator: a boxed
 * record whose primitive is the array of its target, kind and index. A TA_BRAND_REQUEST or
 * TA_BRAND_RESPONSE record (fetch.c) is a boxed record whose primitive is the array of its fields. A
 * TA_BRAND_EVENTTARGET record (events.c) is a boxed record whose primitive is the array of its state
 * (TA_TARGET_LISTENERS), as an AbortSignal's is; a TA_BRAND_EVENT record one whose primitive is the
 * array of its fields (a MessageEvent's carries five more). A TA_BRAND_MESSAGECHANNEL record
 * (events.c) is a boxed record whose primitive is the array of its two ports; a
 * TA_BRAND_MESSAGEPORT record one whose primitive is the array of its state, its listener list
 * first, as an EventTarget's is. A TA_BRAND_SHADOW_REALM record (shadow-realm.c) is a boxed record
 * whose primitive is its guest realm's index, a Number. */
enum { TA_BRAND_NONE, TA_BRAND_ARGUMENTS, TA_BRAND_ITERATOR_HELPER, TA_BRAND_GENERATOR, TA_BRAND_REGEXP, TA_BRAND_PROMISE, TA_BRAND_DATE,
       TA_BRAND_COLLECTION, TA_BRAND_UINT8ARRAY, TA_BRAND_DOMEXCEPTION, TA_BRAND_TEXTENCODER, TA_BRAND_TEXTDECODER,
       TA_BRAND_ARRAYBUFFER, TA_BRAND_DATAVIEW, TA_BRAND_FINALIZATION, TA_BRAND_URL, TA_BRAND_URLSEARCHPARAMS,
       TA_BRAND_INTL, TA_BRAND_TEMPORAL, TA_BRAND_DISPOSABLE, TA_BRAND_ASYNC_DISPOSABLE, TA_BRAND_HEADERS,
       TA_BRAND_ABORTCONTROLLER, TA_BRAND_ABORTSIGNAL, TA_BRAND_PAIRS_ITERATOR, TA_BRAND_REQUEST, TA_BRAND_RESPONSE,
       TA_BRAND_EVENTTARGET, TA_BRAND_EVENT, TA_BRAND_MESSAGECHANNEL, TA_BRAND_MESSAGEPORT, TA_BRAND_SHADOW_REALM };

/* A promise: an ordinary record and its internal slots (ECMA-262 27.2.6): its state (0 pending,
 * 1 fulfilled, 2 rejected), its result, whether a handler was ever attached, and the handle of a
 * guest array of its pending reactions, three slots each (capability, on fulfilled, on rejected),
 * or 0 while none is pending. Its rejection_state is HostPromiseRejectionTracker's (promise.c),
 * TA_REJECTION_NONE unless the engine tracks rejections, in the record's padding. */
typedef struct {
    ta_record ordinary;
    ta_binary64 result;
    uint32_t reactions;
    uint8_t state;
    bool handled;
    uint8_t rejection_state;
} ta_promise_record;

_Static_assert(sizeof(ta_promise_record) == offsetof(ta_promise_record, reactions) + 8,
               "rejection_state takes the promise record's padding: a promise stays as large");

enum {
    TA_REJECTION_NONE = 0,     /* Not tracked, or handled within the turn it was rejected in. */
    TA_REJECTION_PENDING = 1,  /* Rejected unhandled during this turn. */
    TA_REJECTION_REPORTED = 2, /* Its "reject" was sent. */
    TA_REJECTION_HANDLED = 3   /* Handled after its "reject" was sent. */
};

/* Index properties are views into the original UTF-16 backing. Image and
 * managed strings borrow it. Immediate characters retain up to two units. */
typedef struct {
    ta_boxed_record boxed;
    ta_bytes units;
    uint8_t immediate[4];
} ta_string_box;

/* A typed array's element type (ECMA-262 23.2, Table 71), kept in its ta_byte_box; Uint8 is 0, so a
 * box made before the others existed reads as a Uint8Array. Elements are stored little-endian.
 * BigInt64 and BigUint64 hold BigInts (content type BigInt): their arrays' indices are
 * TA_INDICES_BIGINT, and a read makes a BigInt (ta_push_bigint_bits). */
enum {
    TA_ELEMENT_UINT8, TA_ELEMENT_INT8, TA_ELEMENT_UINT8CLAMPED, TA_ELEMENT_INT16, TA_ELEMENT_UINT16,
    TA_ELEMENT_INT32, TA_ELEMENT_UINT32, TA_ELEMENT_FLOAT32, TA_ELEMENT_FLOAT64, TA_ELEMENT_FLOAT16,
    TA_ELEMENT_BIGINT64, TA_ELEMENT_BIGUINT64, TA_ELEMENT_COUNT
};

/* The bytes of one element of the type. */
static inline size_t ta_element_size(uint8_t type)
{
    static const uint8_t sizes[TA_ELEMENT_COUNT] = {1, 1, 1, 2, 2, 4, 4, 4, 8, 2, 8, 8};
    return sizes[type];
}

/* The unsigned little-endian integer of the element's bytes. */
static inline uint64_t ta_element_bits(const uint8_t *at, size_t size)
{
    uint64_t bits = 0;
    for (size_t index = size; index > 0; --index) bits = bits << 8 | at[index - 1];
    return bits;
}

/* The Number an element holds (GetValueFromBuffer, 25.1.3.15, little-endian). */
static inline double ta_element_number(const uint8_t *at, uint8_t type)
{
    uint64_t bits = ta_element_bits(at, ta_element_size(type));
    switch (type) {
        case TA_ELEMENT_INT8: return (double)(int8_t)(uint8_t)bits;
        case TA_ELEMENT_INT16: return (double)(int16_t)(uint16_t)bits;
        case TA_ELEMENT_INT32: return (double)(int32_t)(uint32_t)bits;
        case TA_ELEMENT_FLOAT32: {
            union { uint32_t bits; float value; } pun = {(uint32_t)bits};
            return (double)pun.value;
        }
        case TA_ELEMENT_FLOAT64: {
            union { uint64_t bits; double value; } pun = {bits};
            return pun.value;
        }
        case TA_ELEMENT_FLOAT16: { /* IEEE 754 binary16: a sign, five exponent bits and ten fraction bits. */
            uint64_t exponent = bits >> 10 & 0x1f, fraction = bits & 0x3ff;
            union { uint64_t bits; double value; } pun;
            if (exponent == 0) pun.value = (double)fraction * 0x1p-24;
            else if (exponent == 0x1f) pun.bits = fraction ? UINT64_C(0x7ff8000000000000) : UINT64_C(0x7ff0000000000000);
            else pun.bits = (exponent - 15 + 1023) << 52 | fraction << 42;
            return bits & 0x8000 ? -pun.value : pun.value;
        }
        default: return (double)bits;
    }
}

/* The low bits of ToInt8 to ToUint32 (7.1.6 to 7.1.11): the integer modulo 2^(8 * size), which is
 * the low bytes of its two's complement when it fits 64 bits. */
static inline uint64_t ta_modular(double number, size_t size)
{
    if (number > -0x1p63 && number < 0x1p63 && number == (double)(int64_t)number) return (uint64_t)(int64_t)number;
    if (number != number || number - number != 0) return 0;
    double integer = ta_round_integral(TA_OP_F64_TRUNC, number);
    double modulus = size == 4 ? 4294967296.0 : size == 2 ? 65536.0 : 256.0;
    return (uint64_t)(integer - ta_round_integral(TA_OP_F64_FLOOR, integer / modulus) * modulus);
}

/* ToUint8Clamp (7.1.12): clamped to 0..255, a half rounded to even. */
static inline uint64_t ta_clamp_uint8(double number)
{
    if (!(number > 0)) return 0;
    if (number >= 255) return 255;
    double floor = ta_round_integral(TA_OP_F64_FLOOR, number);
    if (number - floor < 0.5) return (uint64_t)floor;
    if (number - floor > 0.5) return (uint64_t)floor + 1;
    return (uint64_t)floor % 2 ? (uint64_t)floor + 1 : (uint64_t)floor;
}

/* The binary16 bits of a Number, rounded to nearest, ties to even (ta_round_f16). */
static inline uint64_t ta_half_bits(double number)
{
    union { double value; uint64_t bits; } rounded = {ta_round_f16(number)};
    uint64_t sign = rounded.bits >> 48 & 0x8000;
    rounded.bits &= ~(UINT64_C(1) << 63);
    if (rounded.value != rounded.value) return 0x7e00;
    if (rounded.value > 65504) return sign | 0x7c00;
    if (rounded.value < 0x1p-14) return sign | (uint64_t)(rounded.value * 0x1p24);
    return sign | ((rounded.bits >> 52) - 1023 + 15) << 10 | (rounded.bits >> 42 & 0x3ff);
}

/* The low size bytes of bits, little-endian. */
static inline void ta_store_bits(uint8_t *at, uint64_t bits, size_t size)
{
    for (size_t index = 0; index < size; ++index, bits >>= 8) at[index] = (uint8_t)bits;
}

/* SetValueInBuffer (25.1.3.17) of a Number, little-endian. */
static inline void ta_element_store(uint8_t *at, uint8_t type, double number)
{
    size_t size = ta_element_size(type);
    uint64_t bits;
    if (type == TA_ELEMENT_FLOAT64) {
        union { double value; uint64_t bits; } pun = {number};
        bits = pun.bits;
    } else if (type == TA_ELEMENT_FLOAT32) {
        union { float value; uint32_t bits; } pun = {(float)number};
        bits = pun.bits;
    } else if (type == TA_ELEMENT_FLOAT16) bits = ta_half_bits(number); else bits = type == TA_ELEMENT_UINT8CLAMPED ? ta_clamp_uint8(number) : ta_modular(number, size);
    ta_store_bits(at, bits, size);
}

/* A typed array: an ordinary record whose integer indices are views of elements. The bytes are a
 * stretch of a store, a TA_OBJECT_STRING heap object whose buffer holds bytes, not text, which
 * subarray views share; data points into it (NULL when the view is empty), and the collector moves
 * it with the store. */
typedef struct {
    ta_record ordinary;
    ta_bytes bytes;
    uint32_t store, offset; /* The store's handle (0 for none) and where the view starts in it. */
    uint32_t buffer; /* The ArrayBuffer's handle, 0 until it is first read: views that share a store share it. */
    uint32_t declared; /* The byte length it was made with; a resizable ArrayBuffer's resize measures a fixed-length view by it. */
    uint8_t type; /* The element type (TA_ELEMENT_UINT8 to TA_ELEMENT_FLOAT64); bytes.length is a multiple of its size. */
    bool detached; /* Its ArrayBuffer was detached: no store, no bytes (ta_detach_store). */
    bool tracking; /* It views a resizable ArrayBuffer from its offset to the end, whatever the length (length-tracking). */
    bool out_of_bounds; /* A resize left it outside its ArrayBuffer: no bytes until a resize brings it back (IsTypedArrayOutOfBounds). */
    bool immutable; /* It views an immutable ArrayBuffer: its elements are read-only and permanent. */
} ta_byte_box;

/* An ArrayBuffer (ECMA-262 25.1): an ordinary record and the store of its bytes (0 for none), the
 * same store the typed arrays made from it view; a detached one has neither store nor length. A
 * resizable one has its maximum length; a resize gives it a new store of the new length. An
 * immutable one (transferToImmutable, sliceToImmutable) is never written, resized or detached. */
typedef struct {
    ta_record ordinary;
    uint32_t store, length, max_length;
    bool detached, resizable, immutable;
    /* A SharedArrayBuffer (d-shared-memory): store is a TA_OBJECT_SHARED handle, resizable means
     * growable, and length is this session's last reading of the block's length. */
    bool shared;
} ta_buffer_box;

/* Whether a record is a typed array over an immutable ArrayBuffer. */
static inline bool ta_immutable_view(const ta_record *record)
{
    return record && ta_typed_indices(record) && ((const ta_byte_box *)(const void *)record)->immutable;
}

/* A DataView (25.3): an ordinary record, the handle of its ArrayBuffer and the stretch it views;
 * a tracking one views a resizable ArrayBuffer from its offset to the end, whatever the length. */
typedef struct {
    ta_record ordinary;
    uint32_t buffer, offset, length;
    bool tracking;
} ta_data_view_box;

/* A DOMException (WebIDL 3.14.1): an error record and its name and message, both strings; its code
 * is read from the name. */
typedef struct {
    ta_record ordinary;
    ta_binary64 name, message;
} ta_exception_box;

/* A URL (builtin-url.c): a record, its serialization, and its URLSearchParams once read
 * (undefined before). */
typedef struct {
    ta_record ordinary;
    ta_binary64 href, params;
} ta_url_box;

/* A Temporal object (builtin-temporal.c): a record and its internal slots, plain data
 * (ta_temporal_slots in temporal.h). */
typedef struct {
    ta_record ordinary;
    uint64_t slots[12];
} ta_temporal_box;

/* A URLSearchParams (builtin-url.c): a record, the URL it belongs to (undefined for none), and
 * else its own list, as one string. */
typedef struct {
    ta_record ordinary;
    ta_binary64 url, list;
} ta_params_box;

/* A decoder's state between the calls of a stream (Encoding 9.1.1, 14.2.1): UTF-8's code point so far,
 * the bytes it needs and has seen and the next byte's bounds; UTF-16's lead surrogate in code_point
 * (0 for none) and its lead byte (-1 for none). */
typedef struct {
    uint32_t code_point;
    uint8_t needed, seen, lower, upper;
    int16_t lead_byte;
} ta_decoder_state;

/* A TextDecoder (Encoding 7.2): an ordinary record, its encoding (an index of the standard's
 * encodings), its flags and its decoder's state. */
typedef struct {
    ta_record ordinary;
    ta_decoder_state decoder;
    uint8_t encoding;
    bool fatal, ignore_bom, bom_seen, do_not_flush;
} ta_decoder_box;

/* A private name (ECMA-262 6.2.12) is a symbol no guest code can name: a class evaluation makes
 * one per private identifier its body declares and keeps it in a cell of the class scope. Its
 * private_kind says how a reference resolves. A field's name keys an own property of each object
 * that has the field. A method's or accessor's name keys the function or accessor pair on the
 * class's home object (its prototype, or the class for a static one), and an object has it when
 * it has the brand, whose own key the object carries and whose description names that home
 * object once the class defines its first such element. Private keys are hidden and private_name
 * in a ta_key, so no reflection lists them. The kind and brand fill the symbol's padding. */
typedef struct { uint64_t description; bool registered; uint8_t private_kind; uint32_t brand; } ta_symbol;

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

typedef enum { TA_OBJECT_BIGINT, TA_OBJECT_STRING, TA_OBJECT_TABLE, TA_OBJECT_ARRAY, TA_OBJECT_ITERATOR, TA_OBJECT_SYMBOL, TA_OBJECT_RECORD, TA_OBJECT_CELL, TA_OBJECT_CLOSURE, TA_OBJECT_WEAK_REF, TA_OBJECT_LAYOUT, TA_OBJECT_BOUND_FUNCTION, TA_OBJECT_ACCESSOR, TA_OBJECT_FREE, TA_OBJECT_NAMESPACE, TA_OBJECT_PROXY, TA_OBJECT_SHARED } ta_object_kind;

/* A handle's slot: its kind and its payload. */
typedef struct {
    uint8_t kind;
    bool nonextensible;
    uint8_t flags; /* TA_OBJECT_FLAT for strings that point straight at their bytes without ta_buffer. */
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
        /* raw_json is the [[IsRawJSON]] internal slot; brand marks an arguments object (its
         * builtinTag), a generator, whose record is a ta_generator_record, or a RegExp made at run time. Hibernation and
         * snapshots must carry both. */
        struct { ta_record *record; uint32_t regexp; bool error, boxed, raw_json; uint8_t brand; } ordinary;
        ta_closure *closure;
        ta_bound_function *bound;
        uint64_t cell;
        /* A WeakRef's [[WeakRefTarget]] and its own properties: the handle of a record beside it,
         * 0 for none (ta_collection_properties). */
        struct { uint64_t target; uint32_t properties; } weak_ref;
        uint32_t next_free;
        uint32_t namespace_index; /* The module's namespace descriptor (d-namespace-object). */
        struct { ta_binary64 target, handler; } proxy; /* A Proxy's [[ProxyTarget]] and [[ProxyHandler]] (null once revoked). */
        /* A shared memory block the host lent (d-shared-memory): one reference, released when the
         * handle dies or the realm closes. Its bytes lie outside the heap and never move. */
        ta_tinyscript_shared_block *shared;
    } value;
} ta_object;

/* The arguments mark fits the ordinary struct's padding: no object grows for it. */
_Static_assert(sizeof ((ta_object *)0)->value.ordinary <= sizeof(ta_accessor_descriptor), "ordinary objects outgrow the union");
_Static_assert(sizeof(ta_object) == 24, "ta_object stays 24 bytes");

static inline uint8_t *ta_string_bytes(const ta_object *object)
{
    return (object->flags & TA_OBJECT_FLAT) ? object->value.string.data : object->value.string.storage->data;
}

static inline ta_buffer *ta_string_storage(const ta_object *object)
{
    return (object->flags & TA_OBJECT_FLAT) ? NULL : object->value.string.storage;
}

static inline ta_object ta_flat_string(uint8_t *data, uint32_t length)
{
    return (ta_object){.kind = TA_OBJECT_STRING, .flags = TA_OBJECT_FLAT,
        .value.string = {.data = data, .length = length, .hash = 0}};
}
/* A private name's kind and brand fill a symbol's padding: no object grows for them. */
_Static_assert(sizeof(ta_symbol) <= sizeof(ta_accessor_descriptor), "symbols outgrow the union");

/* The bytes a record's heap payload holds: a record, or a box of one kind. */
static inline size_t ta_record_size(const ta_object *object)
{
    const ta_record *record = object->value.ordinary.record;
    if (record->indices) return record->indices == TA_INDICES_STRING ? sizeof(ta_string_box) : sizeof(ta_byte_box);
    if (object->value.ordinary.boxed) return sizeof(ta_boxed_record);
    if (object->value.ordinary.brand == TA_BRAND_GENERATOR) return sizeof(ta_generator_record);
    if (object->value.ordinary.brand == TA_BRAND_DOMEXCEPTION) return sizeof(ta_exception_box);
    if (object->value.ordinary.brand == TA_BRAND_TEXTDECODER) return sizeof(ta_decoder_box);
    if (object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER) return sizeof(ta_buffer_box);
    if (object->value.ordinary.brand == TA_BRAND_DATAVIEW) return sizeof(ta_data_view_box);
    if (object->value.ordinary.brand == TA_BRAND_URL) return sizeof(ta_url_box);
    if (object->value.ordinary.brand == TA_BRAND_URLSEARCHPARAMS) return sizeof(ta_params_box);
    if (object->value.ordinary.brand == TA_BRAND_TEMPORAL) return sizeof(ta_temporal_box);
    return object->value.ordinary.brand == TA_BRAND_PROMISE ? sizeof(ta_promise_record) : sizeof(ta_record);
}

/* The intrinsics a built-in creates once and finds again by id. */
enum {
    TA_WELL_KNOWN_GLOBAL_OBJECT, /* The intrinsic global, once a program has named the global object. */
    TA_WELL_KNOWN_INTRINSIC_GLOBAL, /* The global object, in the image heap: copied on write. */
    TA_WELL_KNOWN_SCRIPT_ENVIRONMENT,
    TA_WELL_KNOWN_MATH,
    TA_WELL_KNOWN_ARRAY_PROTOTYPE,
    TA_WELL_KNOWN_FUNCTION_PROTOTYPE,
    TA_WELL_KNOWN_FUNCTION_REGISTRY,
    TA_WELL_KNOWN_ITERATOR_PROTOTYPE,
    TA_WELL_KNOWN_ITERATOR_SPECIES, /* One per iterator family (ta_iterator_family). */
    TA_WELL_KNOWN_NUMBER_PROTOTYPE = TA_WELL_KNOWN_ITERATOR_SPECIES + 5,
    TA_WELL_KNOWN_BIGINT_PROTOTYPE,
    TA_WELL_KNOWN_STRING_PROTOTYPE,
    TA_WELL_KNOWN_BOOLEAN_PROTOTYPE,
    TA_WELL_KNOWN_SYMBOL_PROTOTYPE,
    TA_WELL_KNOWN_REGEXP_PROTOTYPE,
    TA_WELL_KNOWN_REGEXP_CACHE, /* The programs of the last RegExps made at run time (builtin-regexp.c). */
    TA_WELL_KNOWN_ITERATOR_HELPER_PROTOTYPE, /* %IteratorHelperPrototype% (builtin-iterator.c). */
    TA_WELL_KNOWN_WRAP_ITERATOR_PROTOTYPE, /* %WrapForValidIteratorPrototype% (builtin-iterator.c). */
    TA_WELL_KNOWN_ERROR_PROTOTYPE, /* One per error kind, TA_ERROR_COUNT in all. */
    TA_WELL_KNOWN_CONSTRUCTOR = TA_WELL_KNOWN_ERROR_PROTOTYPE + TA_ERROR_COUNT, /* A constructor's
                                                                                 * properties, by slot. */
    TA_WELL_KNOWN_COUNT = TA_WELL_KNOWN_CONSTRUCTOR + TA_CTOR_COUNT
};

/* A cached data property can only change on a write or prototype change.
 * Keep both hits and misses per invocation; clear them on either mutation. */
typedef struct { uint32_t object; int32_t name; uint64_t value; } ta_field_read;
typedef struct { uint32_t layout, prototype, epoch; int32_t name; uint64_t value; } ta_inherited_read;
typedef struct { uint64_t callee, prototype; uint32_t epoch; } ta_function_prototype_read;
/* A name a record of the prototype may add as a plain data field: no key of it on the chain is
 * read-only or an accessor (ta_record_write_plain). */
typedef struct { uint32_t prototype, epoch; int32_t name; } ta_plain_add;
/* A layout's step: the layout of from with one more key, name (ta_put_data_field). */
typedef struct { uint32_t from, to; int32_t name; } ta_shape_step;
/* An export a named read of a module namespace found: by its descriptor and the read's static name. */
typedef struct { const void *descriptor; int32_t name; uint32_t export_index; } ta_namespace_read;
/* One answer of a site's read (ta_site_read) for records of layout: its own field's slot when parent
 * is 0, else value, found on the chain of a record whose prototype is parent; valid in its epoch
 * (ta_cache_epoch_valid). A way whose epoch is 0 is empty. */
typedef struct { uint32_t layout, parent, slot, epoch; uint64_t value; } ta_site_way;
enum { TA_SITE_WAYS = 2 };
/* A record read at site (its instruction) of key (the read's key word): an answer for each of up to
 * TA_SITE_WAYS layouts, the latest first. One cache line. */
typedef struct { const void *site; uint64_t key; ta_site_way ways[TA_SITE_WAYS]; } ta_site_read;
enum { TA_SITE_CACHE_SIZE = 512 };
/* A site's entry: instructions are eight bytes, so a function's sites take consecutive entries. */
static inline uint32_t ta_site_read_at(const void *site)
{
    return (uint32_t)((uintptr_t)site >> 3) & (TA_SITE_CACHE_SIZE - 1u);
}
/* What a dispatched call at site (its instruction) of callee (the callee's word) resolved to: for a
 * closure, its function (target, a ta_prepared_function of the site's module), valid while its
 * handle is the session's (field_epoch); for a native, no target and a route: the module's hook for
 * RegExp.prototype.test (TA_CALL_HOOKED), the interpreter's inline answers (TA_CALL_INLINE), or
 * straight to the general path (TA_CALL_GENERAL), the program's (program_epoch). A function's own
 * slot is looked up at once, as cheap as this entry. */
typedef struct { const void *site; uint64_t callee; const void *target; uint32_t epoch; uint8_t route; } ta_call_site;
enum { TA_CALL_SITE_CACHE_SIZE = 512, TA_CALL_GENERAL = 0, TA_CALL_INLINE = 1, TA_CALL_HOOKED = 2 };
static inline uint32_t ta_call_site_at(const void *site)
{
    return (uint32_t)((uintptr_t)site >> 3) & (TA_CALL_SITE_CACHE_SIZE - 1u);
}
enum { TA_FIELD_CACHE_WAY_BITS = 4, TA_FIELD_CACHE_WAYS = 1 << TA_FIELD_CACHE_WAY_BITS, TA_FIELD_CACHE_SIZE = 32 * TA_FIELD_CACHE_WAYS, TA_IMAGE_KEY_CACHE = 128, TA_LAYOUT_CACHE_SIZE = 256,
    TA_ARRAY_CACHE_SIZE = 64, TA_COLLECTION_CACHE_SIZE = 16, TA_HAS_CACHE_SIZE = 16 * TA_FIELD_CACHE_WAYS, TA_OVERRIDE_CACHE_SIZE = 64, TA_CACHED_RECORD_WORDS = 16,
    TA_INHERITED_CACHE_SIZE = 256, TA_NAMESPACE_CACHE_SIZE = 32, TA_PLAIN_ADD_CACHE_SIZE = 256 };

/* The part of the executor the inline helpers below reach, its first member, so a helper finds
 * it from the opaque pointer: first the running session's own fields (up to fields), then the
 * executor's caches and value stack. Built-ins never name these fields: the executor, the heap and the
 * session layout may move them, and only the helpers here change with them. */
typedef struct {
    uint32_t value_count;
    uint32_t status;
    unsigned pending_error;
    uint32_t pending; /* A native paused mid-run (TA_PENDING_*), a handle of its resume object, or 0. */
    const char *error_message;
    ta_object *objects;
    uint32_t object_count, free_head;
    bool importing_data, has_read_only_fields, has_read_only_index, has_guest_accessors, builtins_patched, has_proxies;
    bool has_prototype_proxies; /* A Proxy or a module namespace has been some object's prototype (ta_mark_prototype). */
    /* A guest accessor may be on some object's chain other than as its own property: one was defined
     * on a prototype, on an object that became one, or on an object of another kind (a function, a
     * collection's properties), or a Proxy or a namespace became a prototype. Implies
     * has_guest_accessors. Without it, a guest accessor is an own property of a record or array
     * whose has_own_accessors is set, and no chain past the receiver holds one. */
    bool has_prototype_accessors;
    bool has_shared; /* The session has held a TA_OBJECT_SHARED handle: collections and close release them. */
    /* well_known and root hold a guest realm's intrinsics: set by ta_guest_realm_switch only, so false
     * in a session at rest, which parks in its program's realm. */
    bool guest_intrinsics;
    uint32_t read_only_mask; /* 32-bit filter over session read-only keys (ta_key_hash & 31). */
    /* Image handles the session has copied (ta_writable_record), by bit id & 63: an image handle whose
     * bit is clear names the image's own object. */
    uint64_t override_mask;
    const ta_record *root; /* Object.prototype: changed only through ta_writable_record. */
    /* While a guest realm runs, the program realm's Array.prototype, which an array whose prototype
     * is implicit (0) inherits from in every realm; 0 while the program realm runs, where well_known
     * holds it (ta_implicit_array_prototype, ta_guest_realm_switch). */
    uint32_t program_array_prototype;
    ta_arena managed;
    const uint32_t *image_slots; /* The image's first function table, by slot. */
    uint32_t image_slot_count;
    const ta_object *image_top; /* The image heap's object table top (handle TA_IMAGE_BASE + k at image_top - k). */
    uint32_t image_count;
    ta_field_read fields[TA_FIELD_CACHE_SIZE];
    /* Records fields or has_fields may hold an entry of, by bit id & (64 * TA_CACHED_RECORD_WORDS - 1),
     * set as an entry is made and cleared only with both caches: a record whose bit is clear has none. */
    uint64_t cached_records[TA_CACHED_RECORD_WORDS];
    uint64_t cached_sets; /* The sets of fields that may hold an entry, by bit. */
    /* The image's, swapped in with the session's own entries over them (ta_image_heap). */
    uint32_t well_known[TA_WELL_KNOWN_COUNT];
    /* From here on, initialized by live range or cache sentinel. */
    ta_binary64 values[TA_VALUE_DEPTH];
    struct { int32_t name; ta_key key; } image_keys[TA_IMAGE_KEY_CACHE];
    /* The running session's epoch for the caches below: moved by a prototype's write, a collection
     * and every swap of sessions; below ta_program_epoch_first. */
    uint32_t field_epoch;
    /* The program's epoch, ta_program_epoch_first and above: moved only when another program's
     * session comes in (ta_new_program_epoch). An answer that holds in every session of the program
     * that sees its image as built (ta_answer_epoch) carries it, and survives swaps between them. */
    uint32_t program_epoch;
    /* What such an answer carries and is checked against now: program_epoch while the session sees
     * its image as built (ta_session_clean), else field_epoch, so that the session neither uses nor
     * makes an answer another session could read. ta_refresh_shared_epoch keeps it. */
    uint32_t shared_epoch;
    struct { uint32_t epoch; int32_t name; uint64_t value; } array_fields[TA_ARRAY_CACHE_SIZE];
    /* A method a string primitive reads by name from String.prototype's chain, while no prototype has been
     * written since (epoch, field_epoch). */
    struct { uint32_t epoch; int32_t name; uint64_t value; } string_fields[TA_ARRAY_CACHE_SIZE];
    /* A method a Map or a Set without own properties reads by name from its prototype's chain (or
     * its kind's intrinsic one), while no prototype has been written since (field_epoch). */
    struct { uint32_t epoch; int32_t name; uint32_t kind; uint64_t value; } collection_fields[TA_COLLECTION_CACHE_SIZE];
    struct { uint32_t object, epoch; int32_t name; uint8_t present; } has_fields[TA_HAS_CACHE_SIZE];
    /* By element type: a prototype whose chain reads a typed array's "length" through the intrinsic
     * getter, while no prototype has been written since (field_epoch). */
    struct { uint32_t prototype, epoch; } typed_lengths[TA_ELEMENT_COUNT];
    /* A prototype whose Object.keys lists nothing (a for-in reaching Object.prototype), while no
     * prototype has been written since (field_epoch). */
    struct { uint32_t prototype, epoch; } keyless;
    /* The field_epoch at which RegExp.prototype.exec was last found to be the built-in (ta_bc_plain_regexp). */
    uint32_t regexp_exec_epoch;
    /* The field_epoch at which RegExp.prototype's @@match, exec, flags getter and flag getters were
     * last found to be the built-in ones (ta_regexp_string_match). */
    uint32_t regexp_match_epoch;
    /* For Maps, then Sets: the field_epoch at which the methods a compiled call of a collection's
     * method runs as its intrinsic were last found to be the built-in ones on the prototype of a
     * collection without own properties (ta_collection_plain, ta_collection_call). */
    uint32_t collection_plain[2];
    /* A prototype whose chain holds no index accessor and no Proxy, while no prototype has been
     * written since (field_epoch): an array that inherits from it and has no accessor of its own
     * runs Array.prototype's element methods in the native (ta_elements_plain). */
    struct { uint64_t parent; uint32_t epoch; } plain_chain;
    /* A prototype whose chain gives an array that holds only elements the built-in conversion
     * methods, for a string hint and for the others, while no prototype has been written since
     * (field_epoch): ta_conversion_methods reads it, ta_builtin_conversion fills it. */
    struct { uint64_t parent; uint32_t epoch; bool string, other; } array_methods;
    /* The running realm's guarded array iteration facts, while no prototype has been written since
     * (field_epoch, or shared_epoch when the object is the image's): %ArrayIteratorPrototype%'s
     * well-known handle (0 when not materialized), whether its own next is the intrinsic step, and
     * whether it has an own return and an own numeric key. ta_array_native_iteration and
     * ta_array_pristine share them (ta_array_iterator_facts_get). */
    struct { uint32_t prototype, epoch; bool next, returning, keyed; } array_iterator;
    /* An array's prototype chain from parent whose @@iterator is the intrinsic Array.prototype.values
     * and whose %ArrayIteratorPrototype%.next is the intrinsic step, while no prototype has been
     * written since (field_epoch, or shared_epoch when the chain and the iterator prototype are the
     * image's): arrays with no own @@iterator answer from it (ta_array_native_iteration). */
    struct { uint64_t parent; uint32_t epoch; bool native; } array_iterator_chain;
    /* The running realm's array_pristine answer and the inputs that select it: Object.prototype's
     * identity, the well-known handles of Array.prototype, %IteratorPrototype% and
     * %ArrayIteratorPrototype%, the program realm's implicit Array.prototype, and the epoch while no
     * prototype has been written since (field_epoch, or shared_epoch when the objects are the image's). */
    struct { uint32_t root, array, base, species, program_array, epoch; bool pristine; } array_pristine;
    /* A read a record of the layout with the prototype finds on its chain, not on itself (the layout
     * holds no such key), while no prototype has been written since (field_epoch, or shared_epoch):
     * two ways a set, the fallback of a site whose ways another layout took. */
    ta_inherited_read inherited[TA_INHERITED_CACHE_SIZE];
    /* Names records of a prototype add as plain fields, while no prototype has been written since
     * (field_epoch). */
    ta_plain_add plain_adds[TA_PLAIN_ADD_CACHE_SIZE];
    /* A guest function's prototype property, an object, by the function (a generator's by its value,
     * a constructor's by ta_construct_key's), while no prototype has been written and nothing
     * collected since (field_epoch): ta_generator_prototype and CONSTRUCT_WITH_TARGET mark the
     * function's record a prototype, so a write to it moves field_epoch. */
    ta_function_prototype_read function_prototypes[32];
    /* Object.prototype (root's identity) found to hold none of a property descriptor's six names,
     * while no prototype has been written since (field_epoch): a descriptor that inherits from it
     * reads only its own fields (ta_to_descriptor). */
    struct { uint32_t root, epoch; } descriptor_root;
    /* Layouts ta_put_data_field moved records to, by layout and key; each checked when used, as
     * layouts are collected and their handles reused. */
    ta_shape_step shape_steps[TA_LAYOUT_CACHE_SIZE];
    /* A record read's answers by its site (an instruction of a loaded module, ta_site_read_at), the
     * interpreter's inline cache for up to TA_SITE_WAYS layouts: its own field's slot, or the value an
     * inherited read found on its prototype's chain, while no prototype has been written and nothing
     * collected since (field_epoch, which a swap of sessions moves too), or across the program's
     * sessions (shared_epoch). The executor's, as the caches above. */
    ta_site_read site_reads[TA_SITE_CACHE_SIZE];
    /* Exports found by name (ta_bc_namespace_read); cleared when a linked image is dropped or a
     * session of another module comes in. */
    ta_namespace_read namespace_reads[TA_NAMESPACE_CACHE_SIZE];
    /* A dispatched call's callee by its site (ta_call_site_at), the interpreter's inline cache. */
    ta_call_site call_sites[TA_CALL_SITE_CACHE_SIZE];
    /* By native id, four bits: where ta_call_window sends it when called (ta_invoke_native at once, its
     * one route's test, or every test), made when the executor opens (ta_load_native_routes). */
    uint8_t native_entries[(TA_NATIVE_COUNT + 1) / 2];
} ta_hot_state;

static inline ta_hot_state *ta_hot(ta_tinyscript_executor *invocation)
{
    return (ta_hot_state *)(void *)invocation;
}

static inline const ta_hot_state *ta_hot_view(const ta_tinyscript_executor *invocation)
{
    return (const ta_hot_state *)(const void *)invocation;
}

/* The first program epoch: field epochs stay below it, so an answer's epoch says whose it is. */
static const uint32_t ta_program_epoch_first = UINT32_C(0x80000000);

/* Whether the running session sees its program's image heap as built: no built-in patched, no
 * image object copied (override_mask), and no guest realm's intrinsics swapped in. A read whose
 * chain is the image's then answers what it answers in every such session of the program. Whoever
 * sets one of these flags calls ta_refresh_shared_epoch. */
static inline bool ta_session_clean(const ta_hot_state *hot)
{
    return !hot->builtins_patched && hot->override_mask == 0 && !hot->guest_intrinsics;
}

static inline void ta_refresh_shared_epoch(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    hot->shared_epoch = ta_session_clean(hot) && hot->program_epoch >= ta_program_epoch_first ? hot->program_epoch : hot->field_epoch;
}

static inline void ta_note_builtins_patched(ta_tinyscript_executor *state)
{
    ta_hot(state)->builtins_patched = true;
    ta_refresh_shared_epoch(state);
}

/* Whether a cache's answer of the epoch holds now: the session's, or the program's (shared_epoch).
 * Always false under TA_DEBUG_CACHE_ORACLE, so the oracle's run checks every cached run uncached. */
static inline bool ta_cache_epoch_valid(const ta_hot_state *hot, uint32_t epoch)
{
#ifdef TA_DEBUG_CACHE_ORACLE
    (void)hot;
    (void)epoch;
    return false;
#else
    return epoch == hot->field_epoch || epoch == hot->shared_epoch;
#endif
}

static const uint8_t ta_proto_name[] = "_\0_\0p\0r\0o\0t\0o\0_\0_";
enum { TA_MATH_NAME_REFERENCE = TA_ERROR_NAME_REFERENCE + TA_ERROR_COUNT };
static const struct { uint8_t length; uint8_t units[24]; uint32_t hash; } ta_field_names[] = {
    {12, "l\0e\0n\0g\0t\0h", UINT32_C(0xf32c6ca2)}, {8, "n\0a\0m\0e", UINT32_C(0x701c68f7)},
    {10, "v\0a\0l\0u\0e", UINT32_C(0xa2895e96)}, {8, "d\0o\0n\0e", UINT32_C(0x0cdc594e)},
    {14, "m\0e\0s\0s\0a\0g\0e", UINT32_C(0x7f7aa088)}, {10, "c\0a\0u\0s\0e", UINT32_C(0x39e6eef5)},
    {20, "g\0l\0o\0b\0a\0l\0T\0h\0i\0s", UINT32_C(0x14311e2d)},
    {18, "p\0r\0o\0t\0o\0t\0y\0p\0e", UINT32_C(0x6d3f0feb)}, {22, "c\0o\0n\0s\0t\0r\0u\0c\0t\0o\0r", UINT32_C(0x95d9adcb)},
    {8, "M\0a\0t\0h", UINT32_C(0x2c000081)},
    {18, "l\0a\0s\0t\0I\0n\0d\0e\0x", UINT32_C(0x86a62914)}, {12, "s\0o\0u\0r\0c\0e", UINT32_C(0x76ec0031)},
    {10, "f\0l\0a\0g\0s", UINT32_C(0x1a0600ba)}, {8, "(\0?\0:\0)", UINT32_C(0xf968d522)},
    {16, "w\0r\0i\0t\0a\0b\0l\0e", UINT32_C(0xec2bf3d0)}, {20, "e\0n\0u\0m\0e\0r\0a\0b\0l\0e", UINT32_C(0x18f229b2)},
    {24, "c\0o\0n\0f\0i\0g\0u\0r\0a\0b\0l\0e", UINT32_C(0xb20abf5e)},
    {6, "g\0e\0t", UINT32_C(0xbad25dc1)}, {6, "s\0e\0t", UINT32_C(0x91d965de)},
    {10, "e\0r\0r\0o\0r", UINT32_C(0xce169e93)}, {20, "s\0u\0p\0p\0r\0e\0s\0s\0e\0d", UINT32_C(0xbb91d90e)},
    {12, "e\0r\0r\0o\0r\0s", UINT32_C(0x9811c8bc)}, {8, "n\0e\0x\0t", UINT32_C(0xba6f5081)}, {12, "c\0a\0l\0l\0e\0e", UINT32_C(0x8ef5a6a7)},
    {10, "i\0n\0d\0e\0x", UINT32_C(0x8c2a579f)}, {10, "i\0n\0p\0u\0t", UINT32_C(0x15b38e2e)},
    {12, "g\0r\0o\0u\0p\0s", UINT32_C(0x2289e9f9)}, {14, "i\0n\0d\0i\0c\0e\0s", UINT32_C(0xcc63578e)},
    {8, "J\0S\0O\0N", UINT32_C(0x5f7bdcb6)}, {14, "R\0e\0f\0l\0e\0c\0t", UINT32_C(0x056a60bf)}, {14, "c\0o\0n\0s\0o\0l\0e", UINT32_C(0x2c01dcf6)},
    {12, "M\0o\0d\0u\0l\0e", UINT32_C(0x53c459c9)},
    {22, "p\0e\0r\0f\0o\0r\0m\0a\0n\0c\0e", UINT32_C(0x76c31618)}, {22, "P\0e\0r\0f\0o\0r\0m\0a\0n\0c\0e", UINT32_C(0xe027999c)},
    {20, "t\0i\0m\0e\0O\0r\0i\0g\0i\0n", UINT32_C(0x6856f6b8)},
};

typedef struct {
    ta_bytes units;
    ta_buffer *storage;
    uint8_t single[4];
} ta_string_view;

typedef struct { uint8_t owner; const ta_key *key; } ta_property_reference;

/* The raw getters of RegExp.prototype: source, flags, then one per flag, by its bit (ta_regexp_flag). */
enum { TA_REGEX_SOURCE_GETTER = 1, TA_REGEX_FLAGS_GETTER, TA_REGEX_FLAG_GETTER, TA_REGEX_FLAG_GETTERS = 8 };
/* Beside the flag bits, what ta_regexp_flags found in the flags string. */
enum { TA_REGEX_FLAGS_IRREGULAR = 1 << TA_REGEX_FLAG_GETTERS, TA_REGEX_FLAGS_NULLISH = 2 << TA_REGEX_FLAG_GETTERS };

/* Return through the compiler's ordinary WASM dispatcher. The receiver and
 * the assignment result survive suspension and collection in live VM lanes. */
/* A guest call a property access plans: an accessor (receiver, the getter or setter, the setter's
 * argument and the assignment's result), or a Proxy's trap (trap is its mode, TA_TRAP_GET to
 * TA_TRAP_DELETE: receiver is the handler and target the trap, whose arguments wait on the value
 * stack below the plan's placeholder). The mode and arity fill the padding after setter: every
 * property access zeroes one of these, so it must not grow. arity: the trap's argument count when
 * its mode is a TA_RETURN_ mode of its own (an Object or Reflect method's trap), else 0. */
typedef struct {
    ta_binary64 receiver, target, argument, result;
    bool setter;
    uint8_t trap, arity;
} ta_accessor_call;
/* How a trap's frame converts its result on return: a get's as it is; a has's to a raw truth; a
 * set's to a TypeError when falsy, else the assignment's value; a deleteProperty's to a TypeError
 * when falsy, else a raw true (strict code); a construct's to a TypeError when not an object. */
enum { TA_TRAP_NONE, TA_TRAP_GET, TA_TRAP_HAS, TA_TRAP_SET, TA_TRAP_DELETE, TA_TRAP_CONSTRUCT };
/* A frame's return_mode for a setter: the value of TA_TRAP_GET, whose trap needs no conversion. */
/* An index getter's frame that an array iterator started: TA_RETURN_ITERATION's return (next())
 * makes the iteration result { value, done: false }; TA_RETURN_ENTRY's (an entries step) the pair
 * [index, value], with the index saved below the frame, and TA_RETURN_ENTRY_ITERATION's (an entries
 * next()) the iteration result of that pair. */
/* TA_RETURN_DISCARD: a built-in called for its effects, whose result is dropped (an object spread's copy,
 * whose target stays below the frame as its result, and a descriptor log's commit);
 * TA_RETURN_OWNED and TA_RETURN_ENUMERABLE: Object.getOwnPropertyDescriptor of a proxy answering, as a
 * raw truth, whether the key is its own (hasOwn), or its own and enumerable (for-in).
 * TA_RETURN_CONSTRUCTED: a constructor Reflect.construct called through a value started, whose result
 * is an object it returns or else the receiver saved below the frame, as a construct site's (28.1.2).
 * TA_RETURN_TABLE: a replaced Map.prototype.set or Set.prototype.add a compiled call ran
 * (ta_collection_call), whose result is the collection's handle. */
enum { TA_RETURN_PLAIN = TA_TRAP_NONE, TA_RETURN_SAVED = TA_TRAP_GET, TA_RETURN_HANDLE = TA_TRAP_CONSTRUCT + 1,
       TA_RETURN_ITERATION, TA_RETURN_ENTRY, TA_RETURN_ENTRY_ITERATION, TA_RETURN_DISCARD, TA_RETURN_OWNED,
       TA_RETURN_ENUMERABLE, TA_RETURN_GENERATOR_STEP, TA_RETURN_GENERATOR_VALUE, TA_RETURN_CONSTRUCTED,
       TA_RETURN_TABLE };
/* A get, has, set or deleteProperty trap over a target property that is not configurable, or a target
 * that is not extensible: its result is checked against the target (ECMA-262 10.5.7 to 10.5.10), which
 * the trap's entry saves below its frame. A flag of the trap and of its frame's return_mode. */
enum { TA_TRAP_CHECKED = 0x80 };

/* OwnPropertyKeys visits integer indices numerically, the remaining strings
 * in creation order, then symbols in creation order. The order buffer is the
 * destination array itself, so there is no second key list to allocate. */
typedef struct {
    const ta_ordered_table *table;
    const ta_array *dense; /* A dense array's elements: slot i is index i. */
    const ta_record *compact;
    ta_string_view string;
    uint32_t slots, named, indices;
    bool byte_indices; /* The indices read string.units as elements of element_type, a typed array's. */
    bool bigint_indices; /* Its elements are BigInts, which ta_own_slot_value makes. */
    uint8_t element_type;
    ta_map_pair fixed[TA_INLINE_FIELDS];
} ta_own_source;

enum { TA_SKIP_KEY, TA_INDEX_KEY, TA_TEXT_KEY, TA_SYMBOL_KEY };

typedef struct { uint64_t *slots; uint32_t count, consecutive; } ta_property_order;

typedef enum { TA_PROPERTY_INVALID, TA_PROPERTY_ABSENT, TA_PROPERTY_HIDDEN, TA_PROPERTY_ENUMERABLE } ta_own_attributes;

typedef struct { bool read_only, permanent; } ta_property_flags;

typedef struct { ta_binary64 receiver, name; } ta_property_query;

typedef struct { const ta_binary64 *values; uint32_t count; } ta_native_arguments;

/* A promise native's call: its id, receiver and arguments, and the base of its operand window. */
typedef struct {
    unsigned id;
    ta_binary64 receiver;
    ta_native_arguments arguments;
    uint32_t base;
    bool truth_result;
} ta_promise_native_call;

/* An export's outcome kept below the promise driver while it runs the queued jobs. */
typedef struct {
    ta_binary64 value;
    bool has_result, thrown;
    uint8_t lane;
} ta_promise_outcome;

bool ta_promise_native(ta_tinyscript_executor *state, const ta_promise_native_call *call);
/* An async function's start: its generator, whether the call wants a truth result, and whether its
 * promise is the host's (a module body's, which the start function settles on), never tracked by
 * HostPromiseRejectionTracker. */
typedef struct { ta_binary64 generator; bool truth_result, host_owned; } ta_async_call;
bool ta_promise_async(ta_tinyscript_executor *state, const ta_async_call *call);
bool ta_promise_is(const ta_tinyscript_executor *state, ta_binary64 value);
/* A promise's state (0 pending, 1 fulfilled, 2 rejected) and its value or reason; false when value is
 * no promise. */
typedef struct {
    uint32_t state;
    ta_binary64 result;
} ta_promise_settlement;
bool ta_promise_settled_state(const ta_tinyscript_executor *state, ta_binary64 value, ta_promise_settlement *settlement);
bool ta_promise_operation(ta_tinyscript_executor *state);
bool ta_promise_prototype(ta_tinyscript_executor *state);
bool ta_promise_statics(ta_tinyscript_executor *state, ta_record *constructor);
bool ta_promise_drain(ta_tinyscript_executor *state, const ta_promise_outcome *outcome);
/* An async host request's reply (the host protocol): its promise's [resolve, reject], the
 * value, and whether it is thrown. */
typedef struct { ta_binary64 functions, value; bool thrown; } ta_settle_job;
/* Queues the job that settles the request's promise: resolve or reject called with the value, as a
 * reaction job calls its handler, so the resolution (a thenable's included) runs as guest code
 * among the jobs. */
bool ta_promise_queue_settle(ta_tinyscript_executor *state, const ta_settle_job *settle);
/* A new pending promise as [resolve, reject, promise], pushed: a later reply's settle job calls its
 * resolving functions (ta_settle_job). */
bool ta_promise_with_settle(ta_tinyscript_executor *state);
void ta_promise_drained(ta_tinyscript_executor *state, ta_promise_outcome *outcome);
/* An export's result in its lane: when it is a promise, the host handles it, so its rejection is
 * not reported (HostPromiseRejectionTracker, promise.c). */
void ta_rejection_returned(ta_tinyscript_executor *state, ta_binary64 value, uint8_t lane);
/* The answer to TA_ERROR_JOB_TAKE: with room, the next job; without, undefined, which ends the drain
 * with the jobs left queued. */
bool ta_promise_next(ta_tinyscript_executor *state, bool room);

typedef struct { unsigned fields; ta_binary64 values[TA_DESC_COUNT]; } ta_descriptor_input;
/* ToPropertyDescriptor (6.2.6.5) of an object whose fields read without guest code. */
bool ta_to_descriptor(ta_tinyscript_executor *state, ta_binary64 input, ta_descriptor_input *out);

typedef struct { ta_own_source own; ta_property_order order; } ta_json_object_members;

/* What its image says about a guest function value (ta_function_info): its kind (0: none, or a
 * bound function), its source arity, its name's literal reference, and its source text when the
 * image keeps it (UTF-8; empty otherwise), and its argument reach (ta_prepared_function). A function
 * compiled at run time reads its own image. */
typedef struct { uint8_t callable_kind, source_arity; uint32_t name; ta_bytes source; uint8_t argument_reach; } ta_guest_function;

/* The heap and the image (object.c, prepare.c, realm.c). */
ta_ordered_table *ta_symbol_registry(ta_tinyscript_executor *state);
bool ta_native_extensible(const ta_tinyscript_executor *state, uint32_t native);
bool ta_close_native(ta_tinyscript_executor *state, uint32_t native); /* false: LIMIT. */
const ta_record_shape *ta_iterator_result_layout(ta_tinyscript_executor *state);
void ta_keep_alive(ta_tinyscript_executor *state, ta_binary64 target);
ta_bytes ta_module_data(const ta_tinyscript_executor *state);
bool ta_module_literal_find(const ta_tinyscript_executor *state, ta_bytes units, uint32_t *offset);
/* The image's index-th regular expression program (tinyscript.regexp), checked at prepare. */
bool ta_module_regexp(const ta_tinyscript_executor *state, uint32_t index, ta_bytes *program);
/* The executor's words for a match: captures, registers and the backtrack stack. */
uint32_t *ta_regexp_workspace(ta_tinyscript_executor *state, uint32_t *words);
/* A backtrack stack of *words words, full with the used bytes, moved to one of at least twice the
 * words: the executor's grown stack when it is large enough, else a new one from its allocator, kept
 * for later matches until the executor closes. Memory bounds it, nothing else: NULL with a LIMIT
 * raised when there is no allocator or it refuses. *words gets the new stack's size. */
uint32_t *ta_regexp_grow_stack(ta_tinyscript_executor *state, ta_bytes used, uint32_t *words);
/* What a native that may pause keeps on the executor while it runs (d-native-fuel), in the last
 * words of the regular expression workspace, which the engine does not get. fuel is the steps
 * natives may still take in this run: ta_executor_run sets it to the run's fuel. A kernel whose
 * replay repeats it exactly may pause (pausable): it logs the result of each engine run it
 * finishes at the top of the engine's workspace, below the journal, and the engine's backtrack
 * stack stops below the log. When the fuel runs out in a run, the paused run and the log go into
 * the session's resume object (hot.pending). Its replay takes the logged runs from the log and
 * continues the paused one (replaying, the paused run's ordinal in resumed). aside is a value the
 * kernel read before it changed it (@@search's lastIndex). A run whose stack reaches the log drops
 * it (overflowed), and so ends the pausing: that call runs to its end. */
typedef struct {
    uint64_t fuel, aside;
    uint32_t count, words, next, resumed;
    bool pausable, replaying, overflowed;
} ta_native_journal;
enum { TA_NATIVE_JOURNAL_WORDS = 10 };
_Static_assert(sizeof(ta_native_journal) == TA_NATIVE_JOURNAL_WORDS * sizeof(uint32_t), "the journal's words");
ta_native_journal *ta_native_journal_of(ta_tinyscript_executor *state);
ta_tinyscript_status ta_import_concrete_value(ta_tinyscript_executor *state, uint8_t expected,
                                            const ta_tinyscript_value *value);

/* Numeric operations the run loop shares (interpreter.c). */
double ta_extremum(uint8_t opcode, double left, double right);
double ta_integer_value(uint32_t bits);
uint32_t ta_integer_count(uint8_t opcode, uint32_t bits);

/* object.c */
bool ta_managed_store(ta_tinyscript_executor *invocation, const ta_bigint *value);
/* The view of a string by its reference: a heap string inline (ta_string_view_at, below), the rest
 * here. */
bool ta_string_view_beyond(const ta_tinyscript_executor *invocation, double reference, ta_string_view *view);
static inline bool ta_string_view_at(const ta_tinyscript_executor *invocation, double reference, ta_string_view *view);
/* Whether a string value is the ASCII text (builtin-base64.c). */
bool ta_string_is(ta_tinyscript_executor *state, ta_binary64 value, const char *ascii);
/* A literal of code compiled at run time, by its reference (d-linked-images). */
bool ta_linked_literal(const ta_tinyscript_executor *state, uint32_t reference, ta_bytes *units);
/* The data of code compiled at run time from a reference to its end (a BigInt literal's bytes). */
bool ta_linked_data(const ta_tinyscript_executor *state, uint32_t reference, ta_bytes *data);
uint32_t ta_shape_find(const ta_record_shape *shape, const ta_key *key);
uint32_t ta_layout_bucket(uint32_t parent, uint32_t name);
const ta_record_shape *ta_extend_shape(ta_tinyscript_executor *state, const ta_record_shape *parent,
                                              const ta_key *key);
ta_binary64 ta_unit_value(ta_bytes units, size_t index);
const ta_key *ta_own_key(const ta_record *record, const ta_key *key);
bool ta_record_own(const ta_record *r, const ta_key *key, uint64_t *value);
/* Whether a record holds an own numeric key (an index, or a string key that is one). */
bool ta_record_has_numeric_key(const ta_record *record);
/* Where a record's storage grows, and whether a store defines its key's attributes too (a
 * [[DefineOwnProperty]]) or keeps the existing ones (a [[Set]]). */
typedef struct { ta_arena *arena; bool define; } ta_store_mode;
bool ta_record_store(ta_record *r, const ta_map_pair *pair, ta_store_mode storage);
/* Makes a record of a table of its properties, the table's struct out of line in arena. */
bool ta_record_take_table(ta_record *r, const ta_ordered_table *table, ta_arena *arena);
/* Some pairs in a row. */
typedef struct { const ta_map_pair *items; uint32_t count; } ta_map_pairs;
/* Makes a record of at most TA_INLINE_FIELDS pairs of its properties: inline, or a block of two. */
bool ta_record_take_pairs(ta_record *r, ta_map_pairs pairs, ta_arena *arena);
bool ta_put_data_field(ta_tinyscript_executor *state, ta_record *record, const ta_map_pair *pair);
/* The layout a record of this layout takes when it adds the key, as hot.shape_steps remembers it,
 * or NULL. A step names a layout whose parent is this one and whose last key is this key, so a
 * record of this layout lacks the key, and the layout is the one ta_extend_shape finds. */
const ta_record_shape *ta_shape_step_to(const ta_tinyscript_executor *state, const ta_record_shape *shape, const ta_key *key);
ta_binary64 ta_function_proto_ref(void);
ta_binary64 ta_parent_ref(const ta_tinyscript_executor *state, ta_binary64 object);
/* A property key of an object (receiver). */
typedef struct { ta_binary64 receiver; const ta_key *key; } ta_key_query;
/* A property key of a record or an array, by its storage. */
typedef struct { const ta_record *record; const ta_key *key; } ta_record_key;
typedef struct { const ta_array *array; const ta_key *key; } ta_array_key;
/* The key's value on the receiver's prototype chain, receiver included, into value; false when absent. */
bool ta_chain_lookup(const ta_tinyscript_executor *state, ta_key_query query, uint64_t *value);
/* The object on the receiver's prototype chain that holds the key, into holder; false when absent. */
bool ta_chain_holder(const ta_tinyscript_executor *state, ta_key_query query, ta_binary64 *holder);
bool ta_array_lookup(const ta_tinyscript_executor *state, ta_array_key query, uint64_t *value);
uint64_t ta_array_element(const ta_tinyscript_executor *state, const ta_array *array, double index);
bool ta_array_index(const ta_key *key);
/* An array's own element or other key but length: its value, into value; false when absent. */
static inline bool ta_array_get(const ta_array *array, const ta_key *key, uint64_t *value)
{
    if (array->sparse) return ta_map_get(array->sparse, key, value);
    uint32_t index = ta_dense_index(key, array->count);
    if (index >= array->count) return false;
    *value = array->values[index];
    return true;
}
/* The words of elements 0..n-1 of an array that holds every one of them, dense or sparse: a sparse
 * table keeps the elements it was made with (ta_array_spread, ta_array_prepare_indexed) at their
 * index's slot. */
static inline uint64_t *ta_array_slots(const ta_array *array)
{
    return array->sparse ? array->sparse->values : array->values;
}
static inline bool ta_array_has(const ta_array *array, const ta_key *key)
{
    return array->sparse ? ta_set_has(array->sparse, key) : ta_dense_index(key, array->count) < array->count;
}
/* The key as the array holds it, with its attributes; NULL when absent or while dense, whose
 * elements have none of their own. */
static inline const ta_key *ta_array_stored_key(const ta_array *array, const ta_key *key)
{
    return array->sparse ? ta_stored_key(array->sparse, key) : NULL;
}
/* Stores a key as ta_record_store does a record's. A dense array stays dense while the key is an
 * element it holds or its next one, without attributes of its own; any other key makes it sparse. */
bool ta_array_store(ta_array *array, const ta_map_pair *pair, ta_store_mode storage);
/* -1 on allocation failure, otherwise the deletion result: a dense array's last element goes,
 * any other makes it sparse first. */
int ta_array_delete(ta_array *array, const ta_key *key, ta_arena *arena);
/* Makes an empty array sparse at once, its table holding elements 0..spec.indexed-1 (undefined)
 * with room for spec.extra more keys (ta_map_prepare_indexed). */
bool ta_array_prepare_indexed(ta_array *array, ta_indexed_table_spec spec, ta_arena *arena);
bool ta_array_put(ta_tinyscript_executor *state, ta_array *array, const ta_map_pair *pair);
bool ta_array_resize(ta_array *array, uint32_t requested);
bool ta_array_length_number(double value);
bool ta_array_set_length(ta_tinyscript_executor *state, ta_array *array, double value);
bool ta_make_key(const ta_tinyscript_executor *state, ta_key *key);
ta_key ta_protocol_key(int id);
/* The key of the iterator protocol's return method, which has no fixed field slot. */
ta_key ta_return_key(void);
ta_key ta_fixed_attributes(int32_t reference, bool writable, bool configurable);
bool ta_new_record(ta_tinyscript_executor *state, const ta_record *proto, const ta_map_pair *first);
bool ta_new_boxed_record(ta_tinyscript_executor *state, const ta_record *proto, ta_binary64 primitive);
bool ta_ensure_root(ta_tinyscript_executor *state);
/* [[GetPrototypeOf]] of a Proxy, run by builtins/object.ts: the prototype it answers, pushed by the
 * frame it starts (proxy.c). */
bool ta_proxy_prototype(ta_tinyscript_executor *state, ta_binary64 proxy);
bool ta_literal_operation(ta_tinyscript_executor *state, uint32_t intrinsic);

/* property.c */
bool ta_compute_property_key(ta_tinyscript_executor *state, ta_binary64 value, ta_key *key);
bool ta_ancestor(const ta_tinyscript_executor *state, ta_binary64 target, ta_binary64 current);
bool ta_prepare_parent_change(ta_tinyscript_executor *state, ta_binary64 object, ta_binary64 parent);
/* Sets object's prototype to parent after ta_prepare_parent_change, or names in `rejection` why the
 * guest may not; false only when the operation fails (LIMIT). */
typedef struct { ta_binary64 object, parent; const char *rejection; } ta_parent_change;
bool ta_try_change_parent(ta_tinyscript_executor *state, ta_parent_change *change);
bool ta_change_parent(ta_tinyscript_executor *state, ta_binary64 object, ta_binary64 parent);
/* The own data slot `slot` of `record` when it holds the field `name`: to read, or, from a record
 * ta_writable_record gave, to write unless read-only or host-owned. */
const uint64_t *ta_guarded_own_slot(const ta_record *record, uint32_t slot, int32_t name);
uint64_t *ta_guarded_writable_slot(ta_record *record, uint32_t slot, int32_t name);
bool ta_accessor_pair(const ta_tinyscript_executor *state, uint64_t raw, ta_accessor_descriptor *out);
/* Plans the call of a setter (plan's target) with receiver, argument and result, into call; pushes the result. */
bool ta_set_plan(ta_tinyscript_executor *state, ta_accessor_call *call, ta_accessor_call plan);
bool ta_complete_access(ta_tinyscript_executor *state, const ta_accessor_call *call);
bool ta_array_prototype(ta_tinyscript_executor *state);
bool ta_parent_of(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *parent);
bool ta_readonly_property(const ta_tinyscript_executor *state, ta_binary64 receiver, const ta_key *key);
/* A property operation (TA_INTRINSIC_PROPERTY_*) on the stack's operands, and the receiver an accessor
 * gets when it is not the object (Reflect's receiver; NULL: the object). */
typedef struct { uint32_t intrinsic; const ta_binary64 *actual; } ta_property_access_request;
bool ta_property_access_plan(ta_tinyscript_executor *state, ta_property_access_request request, ta_accessor_call *call);
/* receiver[name] = value on an ordinary record, where nothing can intercept it: name is a string key,
 * neither __proto__ nor the stack nor read-only, and no accessor on the chain. done says whether it was
 * that write, then made; otherwise nothing is done and the general path (ta_vm_property_on) takes it.
 * False when it failed, with the error the general path would raise. */
typedef struct { ta_binary64 receiver, name, value; bool done; } ta_record_write;
bool ta_record_write_plain(ta_tinyscript_executor *state, ta_record_write *write);
bool ta_get_primitive_prototype(ta_tinyscript_executor *state, uint8_t owner);
bool ta_property_access(ta_tinyscript_executor *state, uint32_t intrinsic);

/* own-property.c */
bool ta_own_source_for(ta_tinyscript_executor *state, ta_binary64 receiver, ta_own_source *source);
void ta_record_own_source(const ta_record *record, ta_own_source *source);
void ta_array_own_source(const ta_array *array, ta_own_source *source);
/* An own slot's key and value; a BigInt typed array's element reads as undefined here, since its
 * BigInt allocates: a caller that uses values reads them with ta_own_slot_value. */
ta_map_pair ta_own_slot(const ta_own_source *s, uint32_t slot);
/* An own slot's key and value, a BigInt typed array's element made; false when that fails. */
typedef struct { const ta_own_source *source; uint32_t slot; } ta_own_position;
bool ta_own_slot_value(ta_tinyscript_executor *state, ta_own_position position, ta_map_pair *pair);
unsigned ta_own_group(const ta_key *key, uint32_t op);
/* An object's own properties and the operation that lists them (TA_INTRINSIC_OBJECT_KEYS, ...). */
typedef struct { const ta_own_source *source; uint32_t op; } ta_own_listing;
bool ta_order_properties(ta_tinyscript_executor *state, ta_own_listing listing, ta_property_order *order);
/* The slot of the i-th property in the order, and its key and value as ta_own_slot reads them. */
uint32_t ta_ordered_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i);
ta_map_pair ta_ordered_own_slot(const ta_own_source *source, const ta_property_order *order, uint32_t i);
bool ta_enumerate(ta_tinyscript_executor *state, uint32_t op);
/* Object.defineProperties' target and its descriptors object. */
typedef struct { ta_binary64 target, descriptors; } ta_definitions;
bool ta_begin_definitions(ta_tinyscript_executor *state, ta_definitions definitions, ta_binary64 result);
ta_own_attributes ta_own_attributes_of(const ta_tinyscript_executor *state, ta_key_query query, ta_property_flags *flags);
bool ta_remove_own_record(ta_tinyscript_executor *state, ta_record *record, const ta_key *key);
bool ta_delete_own(ta_tinyscript_executor *state, ta_key_query query, bool *deleted);
bool ta_delete_property(ta_tinyscript_executor *state, ta_property_query query, bool strict);

/* value.c */
bool ta_value_test(ta_tinyscript_executor *state, uint32_t intrinsic);
ta_binary64 ta_terminal_value(const ta_tinyscript_executor *state);
const ta_binary64 *ta_boxed_primitive(const ta_tinyscript_executor *state, ta_binary64 receiver);
/* The primitive a wrapper method's receiver holds, in place of the receiver; a TypeError unless it is of kind `expected`. */
bool ta_primitive_receiver(ta_tinyscript_executor *state, ta_binary64 *value, uint8_t expected);
bool ta_write_object_tag(ta_tinyscript_executor *state, ta_binary64 receiver, ta_writer *writer);
bool ta_finish_string(ta_tinyscript_executor *state, ta_buffer *storage, size_t before);
bool ta_value_string(ta_tinyscript_executor *state, ta_binary64 value);
bool ta_numeric_type_error(ta_tinyscript_executor *state, ta_binary64 value, const char *reason);
bool ta_value_convert(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_same_value(ta_tinyscript_executor *state, ta_binary64 left, ta_binary64 right);
bool ta_binary_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint);
bool ta_to_numeric(ta_tinyscript_executor *state, ta_binary64 *value);
/* ToBigInt (7.1.13): the BigInt of a value, pushed; a TypeError for a Number, which the BigInt
 * constructor converts (TA_INTRINSIC_VALUE_TO_BIGINT accepts one). */
bool ta_to_bigint(ta_tinyscript_executor *state, ta_binary64 value);

/* Built-ins: each module's block is its own. */

/* builtin-function.c */
uint32_t ta_function_target(const ta_tinyscript_executor *state, double ref);
ta_guest_function ta_function_info(const ta_tinyscript_executor *state, ta_binary64 function);
/* A guest function value: a program's (ta_function_target) or one compiled at run time. */
bool ta_guest_function_value(const ta_tinyscript_executor *state, double ref);
/* linked.c: a function value compiled at run time (a linked image's closure): true, with what its
 * image says about it in info (may be NULL). */
bool ta_linked_function(const ta_tinyscript_executor *state, ta_binary64 value, ta_guest_function *info);
uint32_t ta_function_realm(const ta_tinyscript_executor *state, ta_binary64 function);
/* realm.c (p4-realms): %Object.prototype% of a constructor's guest realm when that is not the running
 * one (GetPrototypeFromConstructor step 4), else 0. */
uint32_t ta_constructor_realm_root(ta_tinyscript_executor *state, ta_binary64 constructor);
/* realm.c: the running guest realm, 0 for the program's. */
uint32_t ta_running_realm(const ta_tinyscript_executor *state);
/* realm.c: gives an array a guest realm makes that realm's Array.prototype in place of zero. */
void ta_realm_array_prototype(const ta_tinyscript_executor *state, ta_array *array);
/* realm.c: a well-known id of the program realm (0), whichever realm runs: the intrinsic an object
 * with an implicit prototype inherits from (an array's, a collection's, an iterator's). An object a
 * guest realm makes names its realm's prototype instead (ta_realm_array_prototype,
 * ta_realm_collection, ta_realm_iterator). */
uint32_t ta_program_well_known(const ta_tinyscript_executor *state, uint32_t id);
/* realm.c: a guest error of kind thrown by [[Construct]] for a derived constructor's result (10.2.2
 * steps 10 to 12), after the constructor's context is removed: of the caller's realm. */
bool ta_construct_error(ta_tinyscript_executor *state, unsigned kind, const char *message);
/* realm.c: a native as a guest realm holds it, its function object there (ta_realm_native); the
 * native itself in the program's realm (0), or where the realm holds none. */
ta_binary64 ta_realm_intrinsic(ta_tinyscript_executor *state, uint32_t native, uint32_t realm);
/* realm.c: pushes the running realm's function object for a native, made and kept in the realm's
 * natives when it holds none yet (a built-in its walk never met, such as %GeneratorFunction%). */
bool ta_push_realm_native(ta_tinyscript_executor *state, uint32_t native);
/* realm.c: the guest realm whose well-known id is handle (whose Error.prototype an object is), else
 * the running one. */
uint32_t ta_well_known_realm(ta_tinyscript_executor *state, uint32_t id, uint32_t handle);
/* realm.c: a guest realm, or a function's, made the running one, *previous the one to give back after. */
bool ta_enter_realm(ta_tinyscript_executor *state, uint32_t realm, uint32_t *previous);
bool ta_enter_function_realm(ta_tinyscript_executor *state, ta_binary64 function, uint32_t *previous);
bool ta_leave_function_realm(ta_tinyscript_executor *state, uint32_t previous);
bool ta_closure_operation(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_make_bound(ta_tinyscript_executor *state, ta_binary64 target, ta_native_arguments args);
/* A promise's resolving functions over the pair record [promise, alreadyResolved]: pushes resolve, then reject. */
typedef struct { uint32_t native; ta_binary64 receiver; double length; } ta_promise_closure;
bool ta_make_resolving_functions(ta_tinyscript_executor *state, ta_binary64 pair);
bool ta_make_promise_closure(ta_tinyscript_executor *state, const ta_promise_closure *closure);
bool ta_make_realm_native(ta_tinyscript_executor *state, uint32_t native, uint32_t realm);
const ta_record *ta_cached_function_record(const ta_tinyscript_executor *state, ta_binary64 function);
/* The [[Prototype]] a generator, async or async generator function's record would take, when the
 * realm has made it; bits 0 for any other function, or before it is made (when nothing holds it). */
ta_binary64 ta_function_kind_parent(const ta_tinyscript_executor *state, ta_binary64 function);
/* The session's function registry, made at its first use and writable: a native's record under index
 * -id, and records a built-in keeps under a native id of its own (builtin-intl.c's cache). */
ta_record *ta_get_function_registry(ta_tinyscript_executor *state);
bool ta_install_home(ta_tinyscript_executor *state, ta_binary64 method, ta_binary64 home);
bool ta_function_properties(ta_tinyscript_executor *state, ta_binary64 *receiver);
bool ta_require_constructor(ta_tinyscript_executor *state, ta_binary64 callee);
/* IsConstructor(callee) (7.2.4), through bound functions and proxies. */
bool ta_constructs(ta_tinyscript_executor *state, ta_binary64 callee);
bool ta_construct_receiver(ta_tinyscript_executor *state, ta_binary64 callee, ta_binary64 new_target);
/* A base constructor's this when new_target is a Proxy whose get trap reads its prototype and no
 * journal can log the read: proxyReceiver in bytecode, its result the receiver (builtins.c). */
bool ta_proxy_receiver_start(ta_tinyscript_executor *state, ta_binary64 new_target);
/* A dynamic function's prototype when its new target is such a Proxy: proxyDynamicPrototype in
 * bytecode sets made's prototype to new_target's, or fallback when that is no object, and
 * answers made in return_mode (builtins.c). */
typedef struct {
    ta_binary64 made, new_target, fallback;
    bool truth_result;
    uint8_t return_mode;
} ta_dynamic_prototype;
bool ta_dynamic_prototype_start(ta_tinyscript_executor *state, const ta_dynamic_prototype *request);
/* GetPrototypeFromConstructor's Get: new_target's prototype property, undefined when it has none. */
bool ta_constructor_prototype(ta_tinyscript_executor *state, ta_binary64 new_target, ta_binary64 *prototype);
/* GetPrototypeFromConstructor (10.1.14): new_target's prototype when it is an object, else the
 * prototype of the intrinsic constructor (a native) in new_target's realm. */
typedef struct { ta_binary64 new_target; uint32_t intrinsic; } ta_prototype_source;
bool ta_prototype_from_constructor(ta_tinyscript_executor *state, const ta_prototype_source *source, ta_binary64 *prototype);
/* value.c: whether ToString of a value can run guest code, looked at one level deep: a Proxy, an
 * object whose @@toPrimitive, toString or valueOf is the program's, an array or a function whose
 * conversion methods are, or an array that holds an object (its own join then decides for its elements). */
bool ta_text_guest(const ta_tinyscript_executor *state, ta_binary64 value);
/* builtin-function.c: GetFunctionRealm's TypeError for a revoked Proxy on the way to function; true when none is. */
bool ta_function_realm_live(ta_tinyscript_executor *state, ta_binary64 function);
/* A native function called or constructed: receiver is this, or new.target when constructing. */
typedef struct { ta_binary64 receiver, method; ta_native_arguments args; } ta_native_invocation;
bool ta_invoke_native_constructor(ta_tinyscript_executor *state, const ta_native_invocation *invocation);
bool ta_box_object(ta_tinyscript_executor *state, ta_binary64 value, uint32_t mode);
/* SetFunctionName's name (a property key) and prefix (an accessor kind, 0 for none). */
typedef struct { ta_binary64 key; uint32_t accessor; } ta_function_naming;
bool ta_name_new_function(ta_tinyscript_executor *state, ta_binary64 function, ta_function_naming naming);
bool ta_link_class(ta_tinyscript_executor *state);
/* The class whose constructor is reference linked under parent (null for extends null), its
 * prototype's [[Prototype]] inherited, which ClassDefinitionEvaluation read: pushes reference. */
typedef struct { double reference; ta_binary64 parent, inherited; } ta_class_link;
bool ta_class_linked(ta_tinyscript_executor *state, const ta_class_link *link);
/* builtins.c: ClassDefinitionEvaluation's read of parent's prototype in bytecode, when a getter or a
 * Proxy's get trap answers it; the bytecode links the class (p6r_link_class). */
bool ta_link_class_start(ta_tinyscript_executor *state, const ta_class_link *link);
/* BoundFunctionCreate (10.4.1.3) with its length and name read: a function bound to target, of
 * prototype, whose name is "bound " and name when that is a string; args are the bound this, then the
 * bound arguments. builtin-function.c; ta_make_bound reads them natively, p6rBind by a Proxy's traps. */
typedef struct { ta_binary64 target, prototype; double length; ta_binary64 name; ta_native_arguments args; } ta_bound_spec;
bool ta_bound_create(ta_tinyscript_executor *state, const ta_bound_spec *spec);
/* builtins.c: Function.prototype.bind of a Proxy (p6rBind), its reads run by the traps; args as ta_make_bound's. */
typedef struct { ta_binary64 target; ta_native_arguments args; uint32_t base; bool truth_result; } ta_bind_request;
bool ta_bind_start(ta_tinyscript_executor *state, const ta_bind_request *request);
/* A global identifier's read (mode TA_ENV_READ, TA_ENV_OPTIONAL or TA_ENV_PRESENT) or write (any
 * other mode, of value) when a Proxy on the global object's chain answers it: its has, get and set
 * traps run in bytecode (p6rGlobalBinding), whose result is the binding's value or, for
 * TA_ENV_PRESENT, whether it exists; a write's result is dropped. */
typedef struct { ta_binary64 global, name; uint32_t mode; ta_binary64 value; } ta_global_proxied;
bool ta_global_binding_start(ta_tinyscript_executor *state, const ta_global_proxied *binding);
bool ta_super_constructor(ta_tinyscript_executor *state);
bool ta_derived_receiver(ta_tinyscript_executor *state, bool bind);
bool ta_register_class_field(ta_tinyscript_executor *state);
bool ta_define_public_field(ta_tinyscript_executor *state);
bool ta_define_class_method(ta_tinyscript_executor *state);

/* builtin-array.c */
bool ta_array_number_span(ta_tinyscript_executor *state);
bool ta_array_instruction(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_function_parameter_list(ta_tinyscript_executor *state, ta_binary64 list);
bool ta_generic_array_iterator(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t mode);
bool ta_array_from_arguments(ta_tinyscript_executor *state, ta_native_arguments args, bool constructor);
bool ta_array_like_length(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *length);
/* An integer index of an array-like receiver. An index getter is refused (d-native-reentry) unless
 * getter is set: its accessor then comes back as is, for a caller that calls it on a guest frame. */
typedef struct { ta_binary64 receiver; uint64_t index; bool getter; } ta_index_read;
bool ta_array_like_index(ta_tinyscript_executor *state, ta_index_read read, uint64_t *out);
/* The two operands of a binary operator; a unary one's left, again as its right. */
typedef struct { ta_binary64 left, right; } ta_operands;
/* A native method by id, its receiver, and its first two arguments (undefined when absent). */
typedef struct { uint32_t id; ta_binary64 receiver, argument, second; } ta_method_call;
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_array_call;
bool ta_array_copy_or_at(ta_tinyscript_executor *state, const ta_array_call *call);
bool ta_array_method(ta_tinyscript_executor *state, const ta_array_call *call);
bool ta_array_from(ta_tinyscript_executor *state, const ta_array_call *call);
/* A visitor mode with this bit runs in bytecode (builtins/array.ts, arrWide): instructions.xsl adds
 * 128 for an array-visitors method whose direct is false. */
enum { TA_WIDE_VISITOR = 128 };
typedef struct { const ta_binary64 *frame; uint32_t id, count; ta_binary64 list, callback, option; bool route; } ta_visitor_call;
bool ta_visitor_route(ta_tinyscript_executor *state, ta_visitor_call *call);
/* An element of a list: its receiver and integral index; Get's value, and whether it was present. */
typedef struct { ta_binary64 receiver; double index; ta_binary64 value; bool present; } ta_list_item;
/* Get(O, index) for an element into item->value: undefined when absent; an accessor is unsupported. */
bool ta_list_read(ta_tinyscript_executor *state, ta_list_item *item);
typedef struct { ta_binary64 value; bool more; } ta_list_step;
bool ta_native_iterator(ta_tinyscript_executor *state, ta_binary64 iterable, ta_binary64 *iterator);
bool ta_native_iterator_step(ta_tinyscript_executor *state, ta_binary64 iterator, ta_list_step *step);
/* Whether value is an iterator of the engine's whose steps call guest code (a RegExp String Iterator
 * over a program's exec), or a string, Map or Set whose @@iterator is not the built-in one, which a
 * native's walk leaves to bytecode. */
bool ta_native_iterator_guest(ta_tinyscript_executor *state, ta_binary64 value);
bool ta_array_mutate(ta_tinyscript_executor *state, const ta_array_call *call);

/* builtin-string.c */
/* A string's UTF-16 units, which last as long as a string's in the heap do: a one-character
 * string's, which a ta_string_view holds in itself, are copied to the heap arena. */
bool ta_string_units(ta_tinyscript_executor *state, double reference, ta_bytes *units);
bool ta_join_text_parts(ta_tinyscript_executor *state, uint32_t first);
/* A join's parts gather on the value stack in levels: TA_JOIN_BATCH parts collapse into one string of
 * level 1, TA_JOIN_BATCH of those into one of level 2, and so on, so the stack stays bounded and each
 * unit is copied once per level rather than once per batch (one running string made a long join
 * quadratic). ta_join_levels_settle counts the parts just pushed and collapses the full levels;
 * ta_join_text_parts from the join's first part ends it. */
enum { TA_JOIN_BATCH = 64, TA_JOIN_LEVELS = 10 /* TA_JOIN_BATCH ** 10 = 2 ** 60 parts. */ };
typedef struct { uint32_t count[TA_JOIN_LEVELS]; } ta_join_levels;
bool ta_join_levels_settle(ta_tinyscript_executor *state, ta_join_levels *levels, uint32_t added);
/* builtin-global.c: console's message for other than one argument (WHATWG Console, Logger). */
bool ta_console_message(ta_tinyscript_executor *state, ta_native_arguments args);
/* A value as console text, as util.inspect formats it (builtin-inspect.c, d-console-inspect): pushes the string. */
bool ta_console_inspect(ta_tinyscript_executor *state, ta_binary64 value);
/* IsRegExp (7.2.6): an object's defined Symbol.match by its truth, else whether it is a RegExp. */
bool ta_is_regexp(ta_tinyscript_executor *state, ta_binary64 value, bool *regexp);
/* A string written into the room at the heap's end: the main gap, or, when the text outgrows it,
 * a larger block from the overflow path, where the text is written again. Write a pass after
 * ta_begin_text while ta_text_again asks for another; ta_end_text pushes the string's reference. */
typedef struct { ta_buffer storage; size_t before, room; ta_writer writer; } ta_text_builder;
bool ta_begin_text(ta_tinyscript_executor *state, ta_text_builder *builder);
bool ta_text_again(ta_tinyscript_executor *state, ta_text_builder *builder);
bool ta_end_text(ta_tinyscript_executor *state, ta_text_builder *builder);
/* builtin-string.c: whether a text of so many bytes can be a string, which holds at most INT32_MAX
 * code units (6.1.4 lets an implementation choose); a RangeError when it cannot. */
bool ta_text_within_limit(ta_tinyscript_executor *state, uint64_t bytes);
static const uint64_t TA_TEXT_LIMIT_BYTES = (uint64_t)INT32_MAX * 2u;
bool ta_string_codes(ta_tinyscript_executor *state, ta_native_arguments args, bool points);
bool ta_string_concat_arguments(ta_tinyscript_executor *state, ta_binary64 receiver, ta_native_arguments args);
bool ta_require_number(ta_tinyscript_executor *state, ta_binary64 value, double *out);
bool ta_apply_text_method(ta_tinyscript_executor *invocation, uint32_t intrinsic);
bool ta_invoke_text_method(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_string_operation(ta_tinyscript_executor *invocation, uint32_t intrinsic);
bool ta_string_raw(ta_tinyscript_executor *state, ta_native_arguments args);
enum { TA_STRING_JOIN_MAX = 8 };
bool ta_string_part(ta_tinyscript_executor *state, bool text);
bool ta_string_join(ta_tinyscript_executor *state, uint32_t count);
typedef struct { ta_binary64 left, right, result; } ta_bc_binary_op;
int ta_bc_string_add(ta_tinyscript_executor *state, ta_bc_binary_op *op);
bool ta_bc_array_join(ta_tinyscript_executor *state, ta_bc_binary_op *op);

/* builtin-number.c */
bool ta_number_predicate(ta_binary64 value, uint32_t predicate);
bool ta_ascii_value(ta_tinyscript_executor *state, ta_bytes ascii);
bool ta_radix_argument(ta_tinyscript_executor *state, ta_binary64 arg, unsigned *out);
bool ta_number_method(ta_tinyscript_executor *state, const ta_method_call *call);
/* isNaN, isFinite, parseFloat and parseInt (call's receiver unused). */
bool ta_numeric_global(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_get_math_object(ta_tinyscript_executor *state);
bool ta_math_original(ta_tinyscript_executor *state);
bool ta_invoke_math_opcode(ta_tinyscript_executor *state, uint8_t opcode, ta_native_arguments args);
bool ta_invoke_math_hypot(ta_tinyscript_executor *state, ta_native_arguments args);
/* A Math function of one or two numbers (call's receiver unused). */
bool ta_invoke_math_exact(ta_tinyscript_executor *state, const ta_method_call *call);

/* builtin-bigint.c */
bool ta_bigint_instruction(ta_tinyscript_executor *invocation, uint32_t intrinsic);
bool ta_convert_bigint(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_bigint_method(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_bigint_width(ta_tinyscript_executor *state, bool signed_result);

/* builtin-collection.c */
bool ta_table_consume(ta_tinyscript_executor *state, ta_ordered_table *table, ta_binary64 element);
/* A Set's element at an index below ta_set_span, in insertion order: a key of type 0 for a deleted one. */
ta_key ta_set_element(const ta_tinyscript_executor *state, const ta_ordered_table *set, uint32_t index);
uint32_t ta_set_span(const ta_ordered_table *set);
/* CanBeHeldWeakly (9.13): an object, or a symbol not in the registry. */
bool ta_can_be_held_weakly(ta_tinyscript_executor *state, const ta_key *key);
/* Set.prototype's union, intersection, difference, symmetricDifference, isSubsetOf, isSupersetOf and
 * isDisjointFrom (the call's argument the set-like) in C, the result pushed and *done set, when the
 * set-like is a Set whose size, has and keys C reads as the intrinsic ones with no guest code; else
 * nothing is pushed and the guest body runs. */
bool ta_set_operation(ta_tinyscript_executor *state, const ta_method_call *call, bool *done);
/* Whether new Map, Set, WeakMap or WeakSet (the construction's method, its receiver the new target)
 * of its first argument runs the iteration driver: an iterable other than those ta_construct_table
 * takes, or an adder on the collection's prototype other than the intrinsic one. */
bool ta_collection_iterates(ta_tinyscript_executor *state, const ta_native_invocation *construction);
/* The coll_set_* leaves of builtins/collections.ts (ta_arrays_intrinsic's). */
bool ta_collection_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_construct_table(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_identity_valid(const ta_tinyscript_executor *state, uint8_t kind, double scalar);
/* A Set's or a Map's operation on the stack. A compiled call of a method (compiled) runs the
 * intrinsic only while ta_collection_plain holds, and otherwise ta_collection_call. */
bool ta_set_instruction(ta_tinyscript_executor *state, uint32_t intrinsic, bool compiled);
bool ta_map_instruction(ta_tinyscript_executor *state, uint32_t intrinsic, bool compiled);
/* A compiled call of a Map's or a Set's method that ta_collection_plain refused, its operands on the
 * stack: the live method, or the intrinsic once the methods are found to be the built-in ones. */
bool ta_collection_call(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_weak_ref_instruction(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_weak_instruction(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_invoke_collection_method(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_map_get_or_insert(ta_tinyscript_executor *state, const ta_method_call *call);
/* The collection a subclass's instance boxes (TA_BRAND_COLLECTION), or receiver itself. */
ta_binary64 ta_collection_value(const ta_tinyscript_executor *state, ta_binary64 receiver);
bool ta_collection_size(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver);
/* The record of a collection's own properties in place of the collection, made when make is set. */
bool ta_collection_properties(ta_tinyscript_executor *state, ta_binary64 *receiver, bool make);
/* A Map, Set, WeakMap, WeakSet or WeakRef (kind) a guest realm makes, its handle on top of the
 * stack, names that realm's prototype in a properties record (OrdinaryCreateFromConstructor's
 * default): one without inherits from the program realm's (ta_parent_ref). The handle stays.
 * ta_realm_collection tests the realm inline, so the program realm pays a load and a branch. */
bool ta_guest_collection(ta_tinyscript_executor *state, uint8_t kind);
static inline bool ta_realm_collection(ta_tinyscript_executor *state, uint8_t kind)
{
    return __builtin_expect(!ta_hot_view(state)->guest_intrinsics, 1) || ta_guest_collection(state, kind);
}

/* builtin-iterator.c */
bool ta_string_iter_element(ta_tinyscript_executor *state);
bool ta_iterator_make(ta_tinyscript_executor *state);
bool ta_iterator_pair(ta_tinyscript_executor *state, uint64_t key, uint64_t value);
unsigned ta_iterator_next_id(const ta_iterator *it);
/* A step in C: false on an error, at an index getter (ta_iterator_getter), or for an array iterator
 * over a Proxy or a length getter (ta_array_step_by_driver), whose step runs on the driver. */
bool ta_iterator_advance(ta_tinyscript_executor *state, ta_iterator *it);
/* Whether a step that answered false stopped before an index getter, not on an error. */
bool ta_iterator_getter(const ta_iterator *it);
/* An index getter an array iterator's step takes: its accessor and index, and whether the step is
 * a next(), which answers an iteration result. */
typedef struct { uint64_t accessor; double index; bool result; } ta_index_getter;
/* The next() of an array iterator whose next element is an index getter: takes the step and fills
 * *getter, else leaves its accessor 0 and the iterator as it was. */
bool ta_iterator_next_getter(ta_tinyscript_executor *state, ta_binary64 receiver, ta_index_getter *getter);
/* Calls the getter a step took on a guest frame (d-native-reentry), whose return makes the step's
 * value, the entry's pair or the iteration result (TA_RETURN_ITERATION and the entry modes). */
bool ta_iterator_call_getter(ta_tinyscript_executor *state, const ta_iterator *it, ta_index_getter getter);
/* An array iterator's step over a Proxy, whose length and element are Gets (its traps), in bytecode
 * (builtins/array.ts, arrIterStep): the iterator, whether it answers the iteration result (a
 * next()) or the value or done marker (a for-of's step), and the driver frame's truth conversion
 * and return mode. */
enum { TA_ARRAY_STEP_RESULT = 1, TA_ARRAY_STEP_VALUE };
typedef struct { ta_binary64 iterator; uint8_t answer; bool truth_result; uint8_t return_mode; } ta_array_step;
bool ta_array_step_start(ta_tinyscript_executor *state, const ta_array_step *request);
/* Whether the iterator's next step runs on the driver: an array-like that is a Proxy, or whose length
 * is an accessor (not a typed array's). */
bool ta_array_step_by_driver(const ta_tinyscript_executor *state, const ta_iterator *it);
/* The arr_iter_* leaves of arrIterStep (ta_arrays_intrinsic's). */
bool ta_array_iterator_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* Whether an arrElements frame below joins list (array-guest.c): its ToString in that join is then
 * "", as engines answer a cycle (the specification's recursion would exhaust the stack). */
bool ta_array_joining(ta_tinyscript_executor *state, ta_binary64 list);
/* taView's intrinsics (array-guest.c): ta_view_default, ta_view_check and ta_view_copy, each
 * taking its operands from the stack and pushing its answer. */
bool ta_view_default_intrinsic(ta_tinyscript_executor *state);
bool ta_typed_create_intrinsic(ta_tinyscript_executor *state);
bool ta_typed_check_intrinsic(ta_tinyscript_executor *state);
bool ta_typed_copy_intrinsic(ta_tinyscript_executor *state);
bool ta_view_check_intrinsic(ta_tinyscript_executor *state);
bool ta_view_copy_intrinsic(ta_tinyscript_executor *state);
bool ta_iter_instruction(ta_tinyscript_executor *state, uint32_t intrinsic);
/* builtin-iterator.c: the running realm's %ArrayIteratorPrototype% facts (its own next is the
 * intrinsic step, it has an own return, it has an own numeric key), cached while no prototype has
 * been written since; next is true and the others false when the prototype is not materialized. */
typedef struct { bool next, returning, keyed; } ta_array_iterator_facts;
void ta_array_iterator_facts_get(ta_tinyscript_executor *state, ta_array_iterator_facts *facts);
/* builtin-iterator.c: whether an array's iteration is the native one: its @@iterator resolves to
 * %Array.prototype.values% and %ArrayIteratorPrototype%.next is the intrinsic step, with no guest
 * code. */
bool ta_array_native_iteration(ta_tinyscript_executor *state, const ta_array *array);
unsigned ta_iterator_family(const ta_iterator *it);
bool ta_iterator_properties(ta_tinyscript_executor *state, ta_binary64 *receiver);
/* An iterator a guest realm makes, its handle on top of the stack, names that realm's prototype of
 * its family (OrdinaryCreateFromConstructor's default, as %ArrayIteratorPrototype%): one without a
 * properties record inherits from the program realm's (ta_parent_ref). The handle stays.
 * ta_realm_iterator tests the realm inline, so the program realm pays a load and a branch. */
bool ta_guest_iterator(ta_tinyscript_executor *state);
static inline bool ta_realm_iterator(ta_tinyscript_executor *state)
{
    return __builtin_expect(!ta_hot_view(state)->guest_intrinsics, 1) || ta_guest_iterator(state);
}
/* Iterator.prototype's get and set [Symbol.toStringTag] (27.1.4.14), the value pushed. */
bool ta_iterator_tag(ta_tinyscript_executor *state, const ta_method_call *call);
/* SetterThatIgnoresPrototypeProperties: object's own key set to value; home (a record id) refuses. */
typedef struct { ta_binary64 object, value; uint32_t home; ta_key key; } ta_ignoring_set;
bool ta_set_ignoring_prototype(ta_tinyscript_executor *state, const ta_ignoring_set *set);
/* Error.prototype.stack's getter and setter (Error Stack Accessor). */
bool ta_error_stack(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_ensure_iterator_species(ta_tinyscript_executor *state, unsigned family);
bool ta_iteration_result(ta_tinyscript_executor *state, ta_binary64 value, bool done);

/* An iterator helper (Iterator.prototype.map, filter, take, drop and flatMap, 27.1.2.1): a boxed
 * record over %IteratorHelperPrototype% whose primitive is an array of its state, never handed out.
 * The state: the underlying iterator and its next method, the mapper or predicate (take and drop:
 * the number of values left), the counter, the kind, the generator state, and a flatMap's inner
 * iterator and its next method (undefined when there is none). builtins/iterator.ts runs its next
 * and return. ta_iterator_helper_make pushes a new helper of the state given;
 * ta_iterator_helper_slots is a helper's state, or NULL for another value. */
enum { TA_HELPER_UNDERLYING, TA_HELPER_NEXT, TA_HELPER_CALLBACK, TA_HELPER_COUNTER, TA_HELPER_KIND, TA_HELPER_STATE,
       TA_HELPER_INNER, TA_HELPER_INNER_NEXT, TA_HELPER_SLOTS };
/* The kinds: the helpers Iterator.prototype makes, Iterator.concat's (whose callback is the array
 * of its items and their @@iterator methods, two by two), and Iterator.from's wrapper over
 * %WrapForValidIteratorPrototype%, which has no generator state. */
enum { TA_HELPER_MAP = 1, TA_HELPER_FILTER, TA_HELPER_TAKE, TA_HELPER_DROP, TA_HELPER_FLATMAP, TA_HELPER_CONCAT, TA_HELPER_WRAP, TA_HELPER_CHUNKS,
       TA_HELPER_WINDOWS, TA_HELPER_ZIP };
/* chunks and windows keep their buffer where flatMap keeps its inner next method: an array, undefined
 * before a chunk starts, null once a partial chunk or window was yielded at exhaustion. Their limit
 * is the size, negative for windows' "allow-partial". */
enum { TA_HELPER_BUFFER = TA_HELPER_INNER_NEXT };
enum { TA_HELPER_SUSPENDED_START, TA_HELPER_SUSPENDED_YIELD, TA_HELPER_RUNNING, TA_HELPER_COMPLETED };
bool ta_iterator_helper_make(ta_tinyscript_executor *state, const ta_binary64 *slots);
/* Whether Array.from called with this as its this value makes a plain array of the running realm:
 * true for its Array and for a value that is not a constructor; another constructor, another
 * realm's Array among them, runs arrFrom in bytecode (iterator-guest.c, ta_array_from_start). */
bool ta_from_makes_array(const ta_tinyscript_executor *state, ta_binary64 constructor);
uint64_t *ta_iterator_helper_slots(ta_tinyscript_executor *state, ta_binary64 value);
/* builtins/iterator.ts's helper leaves, iter_helper_make, iter_helper_state and iter_result. */
bool ta_iterator_helper_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_generator_prototype(ta_tinyscript_executor *state, ta_binary64 callee, ta_binary64 *prototype);
/* Generator.prototype.next, return and throw (method: their native id) on receiver with value. */
typedef struct { ta_binary64 receiver, value; uint32_t method; bool truth_result; uint8_t return_mode; } ta_generator_call;
bool ta_generator_resume(ta_tinyscript_executor *state, const ta_generator_call *call);
ta_generator_record *ta_generator_at(ta_tinyscript_executor *state, double handle);

/* builtin-object.c */
bool ta_borrowed_tag(ta_tinyscript_executor *state, ta_binary64 receiver);
bool ta_prototype_test(ta_tinyscript_executor *state, ta_binary64 parent, ta_binary64 candidate);
bool ta_instance_method(ta_tinyscript_executor *state);
bool ta_ordinary_instance(ta_tinyscript_executor *state);
bool ta_extensibility(ta_tinyscript_executor *state, ta_binary64 argument, uint32_t method);
bool ta_integrity_level(ta_tinyscript_executor *state, ta_binary64 argument, uint32_t method);
bool ta_static_operation(ta_tinyscript_executor *state, unsigned intrinsic, ta_native_arguments args);
bool ta_legacy_set_parent(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 parent);
/* A Reflect method (TA_NATIVE_STATIC_REFLECT_*) and its arguments. */
typedef struct { uint32_t method; ta_native_arguments args; } ta_reflect_call;
bool ta_reflect_property(ta_tinyscript_executor *state, ta_reflect_call reflect, ta_accessor_call *call);
bool ta_descriptors(ta_tinyscript_executor *state, unsigned method, ta_property_query query);
/* [[DefineOwnProperty]] of key on target, for Object.defineProperty or Reflect.defineProperty (method). */
typedef struct { unsigned method; ta_binary64 target; ta_key key; ta_descriptor_input input; } ta_descriptor_definition;
bool ta_apply_descriptor(ta_tinyscript_executor *state, ta_descriptor_definition definition);
bool ta_default_array_species(const ta_tinyscript_executor *state, ta_binary64 list);
bool ta_define_array_result(ta_tinyscript_executor *state);
/* A search's target and an element it meets; includes compares NaN equal to NaN (SameValueZero),
 * indexOf and lastIndexOf strictly. equal is the answer. */
typedef struct { ta_binary64 target, element; bool includes, equal; } ta_search_match;
bool ta_array_search_equal(ta_tinyscript_executor *state, ta_search_match *match);
/* CreateUnmappedArgumentsObject from the array of a call's supplied arguments (builtin-arguments.c). */
bool ta_arguments_from_array(ta_tinyscript_executor *state);
bool ta_define_property(ta_tinyscript_executor *state, unsigned method, ta_native_arguments args);
/* A value a restartable native read before a conversion that may run guest code (its length, a
 * time value): the first attempt keeps *value, and a retry after a guest conversion gets the kept one
 * back in the same order, so the native sees the state from before the conversion
 * (d-native-coercion-replay). Outside a restartable call it leaves *value alone. native.c. */
bool ta_replay_snapshot(ta_tinyscript_executor *state, double *value);
/* Ends a restartable native's replayable conversions: later ones are refused (a no-op elsewhere). */
void ta_replay_close(ta_tinyscript_executor *state);
/* A typed array's fill from an array-like that met an element whose Get or conversion can be guest
 * code: the source, the target, the next index, the length, the target's offset and the answer.
 * ta_replay_fill asks a restartable native's caller to run the rest in bytecode
 * (builtins/typed-array.ts, taFill) once the native returns unsupported; false, asking nothing,
 * outside a restartable native. A length below 0 is not read yet: the driver reads it by Get (a
 * Proxy source's), then checks it against limit, the target's length before the read. */
typedef struct {
    ta_binary64 source, target, answer;
    double index, length, offset;
    bool requested;
    double limit;
} ta_typed_fill;
bool ta_replay_fill(ta_tinyscript_executor *state, const ta_typed_fill *fill);
/* Get through an accessor a native met (raw, a TA_ACCESSOR), on receiver: undefined without a getter;
 * a guest getter's value, which a restartable native's journal logged at its cursor, or else the
 * request for it, which unwinds the native to the replay driver; any other native refuses it with
 * reason. native.c. */
typedef struct { uint64_t raw; ta_binary64 receiver; const char *reason; } ta_getter_read;
bool ta_replay_getter(ta_tinyscript_executor *state, const ta_getter_read *read, ta_binary64 *value);
/* Call(callee, receiver) with no arguments, journaled as a getter is: the value logged at the
 * cursor, or the request, which unwinds a restartable native; any other native refuses it. */
typedef struct { ta_binary64 callee, receiver; const char *reason; } ta_replay_invocation;
bool ta_replay_invoke(ta_tinyscript_executor *state, const ta_replay_invocation *call, ta_binary64 *value);
/* Whether ta_replay_invoke would journal or read a call now: in a restartable native that has not
 * closed its journal, or still has logged calls to read. native.c. */
bool ta_replay_journaling(const ta_tinyscript_executor *state);
/* Whether the journal's next logged read is object's: a replay reads it from there, where the object
 * (a Proxy its own trap revoked) may no longer answer. */
bool ta_replay_logged(const ta_tinyscript_executor *state, ta_binary64 object);
/* Get(proxy, key) through the proxy's get trap, with the proxy as receiver, journaled as a getter
 * is, its value then checked against the target's own property (10.5.8, steps 9 to 11); the key is
 * a String or a Symbol. */
typedef struct { ta_binary64 proxy, key; const char *reason; } ta_trap_read;
bool ta_replay_trap_get(ta_tinyscript_executor *state, const ta_trap_read *read, ta_binary64 *value);
/* The get trap's invariant (10.5.8, steps 9 to 11) on the value a trap answered for Get(proxy, name):
 * a TypeError when the target's own property is a non-configurable read-only data property of
 * another value, or a non-configurable accessor with no getter and the value is not undefined. proxy.c. */
bool ta_proxy_get_checked(ta_tinyscript_executor *state, ta_property_query query, ta_binary64 *value);
/* Whether the proxy's handler has no get trap, so that a read (ToPrimitive's of @@toPrimitive,
 * toString and valueOf; GetPrototypeFromConstructor's of prototype) reads its target as it would:
 * false when it has one; a TypeError once revoked. proxy.c. */
bool ta_proxy_untrapped_get(ta_tinyscript_executor *state, ta_binary64 proxy, bool *untrapped);
/* Object.prototype's __defineGetter__, __defineSetter__, __lookupGetter__ and __lookupSetter__ (Annex B). */
bool ta_legacy_accessor_method(ta_tinyscript_executor *state, const ta_method_call *call);
bool ta_object_from_entries(ta_tinyscript_executor *state, ta_binary64 iterable);
/* CreateDataPropertyOrThrow(target, ToPropertyKey(key), value): an entry of Object.fromEntries. */
typedef struct { ta_binary64 target, key, value; } ta_data_entry;
bool ta_define_entry(ta_tinyscript_executor *state, const ta_data_entry *entry);
bool ta_apply_staged_properties(ta_tinyscript_executor *state);
/* A descriptor log's rows from row on, defined by builtins/object.ts's objCommitDescriptors, which
 * answers nothing: a target that is a Proxy, or an array's length given an object (own-property.c). */
bool ta_commit_descriptors(ta_tinyscript_executor *state, ta_binary64 log, uint32_t row);
bool ta_finish_descriptor(ta_tinyscript_executor *state);
bool ta_record_operation(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_value_predicate(ta_tinyscript_executor *state);

/* builtin-error.c */
bool ta_ensure_error_prototype(ta_tinyscript_executor *state, unsigned kind);
/* An error and the options its constructor was given. */
typedef struct { ta_record *error; ta_binary64 options; } ta_error_options;
bool ta_error_cause(ta_tinyscript_executor *state, ta_error_options given, ta_binary64 *deferred);
/* An error constructor's kind, its arguments and the prototype (not an object: the kind's own). */
typedef struct { unsigned kind; ta_native_arguments args; ta_binary64 prototype; } ta_error_construction;
bool ta_invoke_error(ta_tinyscript_executor *state, const ta_error_construction *construction);
/* type_error(message), a privileged intrinsic of the built-ins' bytecode (d-bc-builtins): throws a
 * TypeError of the current realm with message, a string. */
bool ta_type_error_intrinsic(ta_tinyscript_executor *state);
/* proxy_target(value) and proxy_handler(value), privileged intrinsics of builtins/proxy.ts: a
 * Proxy's [[ProxyTarget]] and [[ProxyHandler]] (null once it is revoked); undefined for any other
 * value, so proxy_handler(value) !== undefined tells a Proxy apart (proxy.c). */
bool ta_proxy_part(ta_tinyscript_executor *state, uint32_t intrinsic);
/* ordinary_operation(operation, object, a, b), a privileged intrinsic of builtins/object.ts: an
 * internal method of an object that is not a Proxy, run by the C of the Reflect method that answers
 * it, which calls no guest code (native.c). operation is one of ta_ordinary_operation. */
typedef enum {
    TA_ORDINARY_GET_OWN_PROPERTY, /* Reflect.getOwnPropertyDescriptor(object, a): a descriptor or undefined. */
    TA_ORDINARY_DEFINE_OWN_PROPERTY, /* Reflect.defineProperty(object, a, b), b a descriptor whose fields are its own data. */
    TA_ORDINARY_OWN_PROPERTY_KEYS, /* Reflect.ownKeys(object). */
    TA_ORDINARY_GET_PROTOTYPE_OF, /* Reflect.getPrototypeOf(object). */
    TA_ORDINARY_SET_PROTOTYPE_OF, /* Reflect.setPrototypeOf(object, a). */
    TA_ORDINARY_IS_EXTENSIBLE, /* Reflect.isExtensible(object). */
    TA_ORDINARY_PREVENT_EXTENSIONS, /* Reflect.preventExtensions(object). */
    TA_ORDINARY_DELETE, /* Reflect.deleteProperty(object, a). */
    /* The property read object[a] and a in object, whose answer is object itself when it would run
     * guest code (a getter, or a Proxy on the chain): the caller then takes the internal methods. */
    TA_ORDINARY_GET,
    TA_ORDINARY_HAS,
    /* The own property a of object when it is not configurable, the only one a Proxy's invariant
     * checks: its descriptor, or undefined when it is absent or configurable. */
    TA_ORDINARY_FIXED_OWN,
    /* Whether object is a typed array and a its CanonicalNumericIndexString (10.4.5): its [[Get]],
     * [[Set]] and [[HasProperty]] answer such a key themselves, never down the chain. */
    TA_ORDINARY_TYPED_KEY,
    TA_ORDINARY_SET, /* Reflect.set(object, a, b): [[Set]] with object as the receiver. */
    TA_ORDINARY_BUILTIN_TAG, /* Object.prototype.toString's builtin tag of object (20.1.3.6 steps 4 to 14). */
    /* The private element a (a field's private name or a class's brand) with value b added to object,
     * a Proxy whose IsExtensible the caller has answered true: the one operation of a Proxy, as no
     * trap sees it (ta_private_add). */
    TA_ORDINARY_PRIVATE_ADD,
    TA_ORDINARY_OPERATIONS
} ta_ordinary_operation;
bool ta_ordinary_operation_intrinsic(ta_tinyscript_executor *state);
/* Object.prototype.toString's builtin tag of an object that is not a Proxy, pushed as a string (value.c). */
bool ta_builtin_tag_value(ta_tinyscript_executor *state, ta_binary64 object);
/* The privileged intrinsics of the block 384 to 447 (d-id-blocks, p5-bc-arrays): the leaves of
 * builtins/array.ts, typed-array.ts, iterator.ts, collections.ts and disposable.ts (builtin-array.c). */
enum { TA_ARRAYS_INTRINSIC_FIRST = 384, TA_ARRAYS_INTRINSIC_COUNT = 64 };
bool ta_arrays_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* promise.c: the privileged intrinsics of the block 512 to 575 (Promise, ShadowRealm and the Web
 * platform's built-ins in bytecode); shadow-realm.c the ShadowRealm's among them. */
enum { TA_PROMISES_WEB_INTRINSIC_FIRST = 512, TA_PROMISES_WEB_INTRINSIC_COUNT = 64 };
/* native.c: the privileged intrinsics of the block 576 to 607 (p6-strict-runtime), leaves of the
 * bytecode built-ins for realms, Proxy and conversions. */
enum { TA_STRICT_RUNTIME_INTRINSIC_FIRST = 576, TA_STRICT_RUNTIME_INTRINSIC_COUNT = 32 };
bool ta_strict_runtime_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_promises_web_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_shadow_realm_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* builtin-web.c: the leaves of builtins/web.ts but its dispatch's (ta_events_intrinsic). */
bool ta_web_intrinsic(ta_tinyscript_executor *state, uint32_t intrinsic);
/* Where an error is made, recorded for its uncaught report (interpreter.c). */
void ta_error_site(ta_tinyscript_executor *state, uint64_t bits);
bool ta_error_operation(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_error_from_reply(ta_tinyscript_executor *state, ta_binary64 data);

/* builtin-json.c */
bool ta_parse_json(ta_tinyscript_executor *state);
bool ta_parse_json_source(ta_tinyscript_executor *state, ta_binary64 *snapshot);
bool ta_stringify_json(ta_tinyscript_executor *state);
bool ta_bc_json_stringify(ta_tinyscript_executor *state, ta_binary64 value, ta_binary64 *result);
bool ta_json_raw(ta_tinyscript_executor *state, uint32_t id, ta_binary64 argument);
/* json_quote, json_parse_source, json_wrapper, json_is_raw and json_native, privileged leaf
 * intrinsics of builtins/json.ts and builtins/regexp-protocol.ts (d-bc-builtins): the argument on
 * top of the stack, replaced by the answer. */
bool ta_json_leaf(ta_tinyscript_executor *state, uint32_t intrinsic);

/* builtin-date.c */
/* What a clock effect's reply makes of the time it reads (ta_clock_effect): new Date()'s object,
 * Date()'s string, or a subclass's new Date() object, whose prototype lies on the stack below the time. */
enum ta_date_form { TA_DATE_OBJECT = 1, TA_DATE_TEXT, TA_DATE_SUBCLASS, TA_DATE_TEMPORAL = 16 /* Temporal.Now.instant's (builtin-temporal.c) */ };
/* What a string form of a time value writes: which parts. */
enum { TA_DATE_PART_DATE = 1, TA_DATE_PART_TIME = 2, TA_DATE_PART_UTC = 4, TA_DATE_PART_ISO = 8 };
/* The string of a time value in a form (toString, toDateString, toTimeString, toUTCString or
 * toISOString), pushed; Invalid Date for NaN. */
bool ta_date_string(ta_tinyscript_executor *state, double time, unsigned parts);
bool ta_date_prototype(ta_tinyscript_executor *state);
bool ta_date_construct(ta_tinyscript_executor *state, ta_binary64 new_target, ta_native_arguments args);
/* A Date native's call: its id, its receiver, its arguments. */
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_date_call;
bool ta_date_method(ta_tinyscript_executor *state, const ta_date_call *call);
/* Date.prototype.toJSON (21.4.4.37): runs ToObject + ToPrimitive(O, number), returning the ISO
 * string directly for an unmodified Date or setting *invoke_target to O for Invoke(O,
 * "toISOString") (builtins/invoke.ts). */
bool ta_date_to_json_call(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *invoke_target);
/* The reply to a clock effect, on top of the stack: replaced by the form's Date or string. */
bool ta_date_from_clock(ta_tinyscript_executor *state, enum ta_date_form form);
/* ToPrimitive by an object's native methods (value.c): the record, the hint, the method (its
 * @@toPrimitive, else undefined; the native that converts, for ta_date_primitive) and the result. */
typedef struct { const ta_record *record; ta_primitive_hint hint; uint64_t method; ta_binary64 *result; } ta_primitive_call;
/* A Date record's primitive by one of Date.prototype's natives (toString, valueOf, @@toPrimitive) for
 * ToPrimitive; a TypeError when the record is not a Date. */
bool ta_date_primitive(ta_tinyscript_executor *state, const ta_primitive_call *call);
/* From the run loop: Date's clock, read as Date.now's effect whose reply ta_date_from_clock turns into
 * the form, and the time zone of the realm swapped in (UTC without one). */
bool ta_clock_effect(ta_tinyscript_executor *state, enum ta_date_form form);
ta_tinyscript_time_zone ta_realm_time_zone(const ta_tinyscript_executor *state);

/* builtin-web.c */
/* DOMException.prototype, pushed; the legacy code constants on a record (the interface object's). */
bool ta_exception_prototype(ta_tinyscript_executor *state);
bool ta_exception_constants_on(ta_tinyscript_executor *state, ta_record *record);
bool ta_exception_construct(ta_tinyscript_executor *state, ta_binary64 new_target, ta_native_arguments args);
/* Whether name, a string, is "DOMException" or a name of WebIDL's DOMException names table. */
bool ta_exception_named(const ta_tinyscript_executor *state, ta_binary64 name);
/* A thrown reply's error map whose name is a DOMException's (the host protocol): a new
 * DOMException of that name and the map's string message (empty for none), with the map's other
 * own fields copied onto it, pushed. */
bool ta_exception_from_reply(ta_tinyscript_executor *state, ta_binary64 data, ta_binary64 name);
/* When *field is DOMException.prototype's name or message getter and receiver a DOMException, *field
 * becomes what the getter gives, read without a call (Error.prototype.toString, an uncaught error). */
void ta_exception_field(const ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 *field);
/* atob, btoa, a call of DOMException without new, and DOMException.prototype's getters. */
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_web_call;
bool ta_web_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* The storage of a string of length UTF-16 units, which the caller writes, and the string made of it,
 * pushed as a native's result (a string of one unit or none is the canonical reference). */
ta_buffer *ta_new_units(ta_tinyscript_executor *state, size_t length);
bool ta_finish_units(ta_tinyscript_executor *state, ta_buffer *storage);
/* A new DOMException of the name and message (ASCII), pushed. */
bool ta_exception_new(ta_tinyscript_executor *state, const char *name, const char *message);
/* A WebIDL DOMString argument's units (ToString; a Symbol is a TypeError). */
bool ta_argument_units(ta_tinyscript_executor *state, ta_binary64 argument, ta_bytes *units);

/* builtin-abort.c */
/* AbortController.prototype or AbortSignal.prototype (native is the constructor), pushed. */
bool ta_abort_prototype(ta_tinyscript_executor *state, uint32_t native);
/* new AbortController() (new AbortSignal() is a TypeError); the call's receiver is the new target. */
bool ta_abort_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* AbortController's and AbortSignal's members and statics, and a call of either without new. */
bool ta_abort_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* An event target's state: its listener list (undefined for none), then an AbortSignal's reason,
 * its source signals (an array for a dependent signal) and the dependent signals that follow it. */
enum { TA_TARGET_LISTENERS, TA_SIGNAL_REASON, TA_SIGNAL_SOURCES, TA_SIGNAL_DEPENDENTS, TA_SIGNAL_WIDTH };
/* A new AbortSignal, not aborted, pushed. */
bool ta_signal_new(ta_tinyscript_executor *state);

/* timers.c */
/* setTimeout and clearTimeout, as the host protocol's timer.set request and timer.cancel notification. */
bool ta_timer_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* AbortSignal.timeout(milliseconds): a new signal a timer aborts with a TimeoutError DOMException. */
bool ta_signal_timeout(ta_tinyscript_executor *state, ta_binary64 milliseconds);

/* events.c */
/* Whether native is the constructor of EventTarget, Event, MessageChannel, MessagePort or
 * MessageEvent, the interfaces events.c builds. */
bool ta_events_interface(uint32_t native);
/* The prototype of one of them (native is the constructor), pushed; Event's phase constants on a
 * record (the interface object's). */
bool ta_events_prototype(ta_tinyscript_executor *state, uint32_t native);
bool ta_event_constants_on(ta_tinyscript_executor *state, ta_record *record);
/* new EventTarget(), new Event(type, init), new MessageChannel() and new MessageEvent(type, init)
 * (new MessagePort() is a TypeError); the call's receiver is the new target. */
bool ta_events_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* EventTarget's and Event's members, and a call of either without new: the natives from
 * TA_NATIVE_GLOBAL_EVENTTARGET to TA_NATIVE_GET_EVENT_TYPE. */
bool ta_events_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* MessageChannel's, MessagePort's and MessageEvent's members, and a call of one without new: the
 * natives from TA_NATIVE_GLOBAL_MESSAGECHANNEL to TA_NATIVE_GET_MESSAGEEVENT_SOURCE. */
bool ta_messaging_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* An event handler's getter and setter: AbortSignal's onabort, MessagePort's onmessage and
 * onmessageerror. */
bool ta_event_handler(ta_tinyscript_executor *state, const ta_web_call *call);
/* The signal aborted with the reason, or an AbortError DOMException for undefined, and each
 * dependent signal that follows it with the same reason (DOM 3.2, "signal abort", before the abort
 * events); *queue, when queue is not NULL, the array of the signals it aborted, the signal first,
 * or undefined when it was aborted already. */
typedef struct { ta_binary64 signal, reason, *queue; } ta_signal_abortion;
bool ta_signal_abort(ta_tinyscript_executor *state, const ta_signal_abortion *abortion);
/* A new dependent signal following each AbortSignal of the array signals (DOM 3.2, "create a
 * dependent abort signal"), pushed; and AbortSignal.any(signals). */
bool ta_signal_dependent(ta_tinyscript_executor *state, ta_binary64 signals);
bool ta_signal_any(ta_tinyscript_executor *state, const ta_web_call *call);

/* builtin-fetch.c */
/* Headers.prototype, pushed. */
bool ta_headers_prototype(ta_tinyscript_executor *state);
/* new Headers(init); the call's receiver is the new target. */
bool ta_headers_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* Headers.prototype's methods, and a call of Headers without new. */
bool ta_headers_method(ta_tinyscript_executor *state, const ta_web_call *call);
/* A new pair iterator of kind (TA_ITER_KEYS, VALUES or ENTRIES) over a Headers or a URLSearchParams,
 * pushed; and its next (HEADERS_ITERATOR_NEXT or URLSEARCHPARAMS_ITERATOR_NEXT). */
typedef struct { ta_binary64 target; unsigned kind; } ta_pairs_iteration;
bool ta_pairs_iterator(ta_tinyscript_executor *state, const ta_pairs_iteration *iteration);
bool ta_pairs_next(ta_tinyscript_executor *state, const ta_web_call *call);

/* fetch.c */
/* Request.prototype or Response.prototype (native is the constructor), pushed. */
bool ta_fetch_prototype(ta_tinyscript_executor *state, uint32_t native);
/* new Request(input, init) and new Response(body, init); the call's receiver is the new target. */
bool ta_fetch_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* Response.json's response from its data's JSON text and its init (builtins/web.ts), pushed. */
bool ta_response_json(ta_tinyscript_executor *state, ta_binary64 text, ta_binary64 init);
/* Request's and Response's members and statics, and a call of either without new: the natives from
 * TA_NATIVE_GLOBAL_REQUEST to TA_NATIVE_PROTO_RESPONSE_TEXT. */
bool ta_fetch_method(ta_tinyscript_executor *state, const ta_web_call *call);

/* builtin-encoding.c */
/* TextEncoder.prototype or TextDecoder.prototype (native is the constructor), pushed. */
bool ta_encoding_prototype(ta_tinyscript_executor *state, uint32_t native);
/* new TextEncoder() and new TextDecoder(label, options); the call's receiver is the new target. */
bool ta_encoding_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* TextEncoder's and TextDecoder's methods and getters, and a call of either without new. */
bool ta_encoding_method(ta_tinyscript_executor *state, const ta_web_call *call);

/* builtin-intl.c (TA_FAMILY_INTL): the natives of p4-intl's block, the Intl namespace the intrinsic
 * global holds when the image builds the family, and an Intl constructor's function record: its
 * prototype, made (VOID for a native that is no Intl constructor). */
enum { TA_INTL_NATIVE_FIRST = 1633, TA_INTL_NATIVE_LAST = 1888, TA_INTL_MORE_FIRST = 2160, TA_INTL_MORE_LAST = 2208 };
/* The Intl objects' natives: the block's, but for BigInt.prototype.toLocaleString, a BigInt
 * method routed as the other locale methods are (ta_intl_routed); and the second block's from
 * Intl.Locale's info methods on (2145 to 2159 are RegExp's legacy accessors). */
static inline bool ta_intl_native(uint32_t id)
{
    return (id >= TA_INTL_NATIVE_FIRST && id <= TA_INTL_NATIVE_LAST && id != TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING) ||
        (id >= TA_INTL_MORE_FIRST && id <= TA_INTL_MORE_LAST);
}
/* Whether an Intl native may run with the Proxies it was given (d-proxy-slice): a constructor or a
 * supportedLocalesOf whose only Proxy is its options, which ta_intl_get reads through the
 * journaled get trap. builtin-intl.c. */
bool ta_intl_takes_locales(uint32_t id);
bool ta_intl_takes_proxy(const ta_tinyscript_executor *state, const ta_native_invocation *invocation);
bool ta_intl_constructor(uint32_t native);
bool ta_intl_namespace(ta_tinyscript_executor *state, ta_record *global);
bool ta_intl_function_record(ta_tinyscript_executor *state, uint32_t native, ta_binary64 *prototype);
/* An Intl constructor's static properties (supportedLocalesOf), on its function record. */
bool ta_intl_function_statics(ta_tinyscript_executor *state, uint32_t native, ta_record *function);
bool ta_intl_construct(ta_tinyscript_executor *state, const ta_native_invocation *invocation);
bool ta_intl_method(ta_tinyscript_executor *state, const ta_native_invocation *invocation);
/* Intl.ListFormat.prototype.format / formatToParts over a guest iterable: iterCollect in bytecode. */
bool ta_intl_list_iterates(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 iterable);
/* The locale-sensitive methods of other built-ins that ta_intl_method answers when the image
 * builds Intl: localeCompare, Number's, BigInt's and Date's toLocaleString methods, and the
 * Temporal types' toLocaleString. */
static inline bool ta_intl_temporal_routed(uint32_t id)
{
    return id == TA_NATIVE_TEMPORAL_DURATION_TOLOCALESTRING || id == TA_NATIVE_TEMPORAL_INSTANT_TOLOCALESTRING ||
        id == TA_NATIVE_TEMPORAL_PLAINDATE_TOLOCALESTRING || id == TA_NATIVE_TEMPORAL_PLAINDATETIME_TOLOCALESTRING ||
        id == TA_NATIVE_TEMPORAL_PLAINMONTHDAY_TOLOCALESTRING || id == TA_NATIVE_TEMPORAL_PLAINTIME_TOLOCALESTRING ||
        id == TA_NATIVE_TEMPORAL_PLAINYEARMONTH_TOLOCALESTRING || id == TA_NATIVE_TEMPORAL_ZONEDDATETIME_TOLOCALESTRING;
}
static inline bool ta_intl_routed(uint32_t id)
{
    return id == TA_NATIVE_PROTO_STRING_LOCALECOMPARE || id == TA_NATIVE_PROTO_NUMBER_TOLOCALESTRING || id == TA_NATIVE_PROTO_BIGINT_TOLOCALESTRING ||
        id == TA_NATIVE_PROTO_DATE_TOLOCALESTRING || id == TA_NATIVE_PROTO_DATE_TOLOCALEDATESTRING ||
        id == TA_NATIVE_PROTO_DATE_TOLOCALETIMESTRING || ta_intl_temporal_routed(id);
}
/* toLocaleLowerCase and toLocaleUpperCase's locale (ECMA-402 19.1.2, TransformCase): the text, made
 * a String, with the language-sensitive mappings of SpecialCasing.txt (Turkish and Azeri's dotted
 * and dotless i, Lithuanian's dot above) applied for the case conversion after. */
typedef struct { ta_binary64 text, locales; bool upper; } ta_intl_case;
bool ta_intl_case_text(ta_tinyscript_executor *state, const ta_intl_case *request, ta_binary64 *text);
/* A code point's canonical combining class (UCD), which TransformCase's conditions read. */
uint32_t ta_unicode_combining_class(uint32_t point);
/* A locale's data from the host (intl-host.c): asks with intl.localeData, parking the call (false,
 * EFFECT), or true at once when the engine has no host packet to write the request in. The reply
 * comes back through ta_intl_reply: ta_intl_resume caches the data and pushes the parked call (an
 * array: method, receiver, whether it constructs, the tag, whether it was a replay driver's retry,
 * then its arguments), which ta_intl_reply makes again as a native call, so that a
 * conversion of the program's replays (d-native-coercion-replay). ta_intl_replaying says whether
 * the call running is a replay driver's retry. */
bool ta_intl_ask_host(ta_tinyscript_executor *state, ta_bytes tag);
ta_tinyscript_status ta_intl_reply(ta_tinyscript_executor *invocation, ta_binary64 data);
bool ta_intl_resume(ta_tinyscript_executor *state, ta_binary64 data);
bool ta_intl_replaying(const ta_tinyscript_executor *state);

/* builtin-url.c */
/* URL.prototype or URLSearchParams.prototype (native is the constructor), pushed. */
bool ta_url_prototype(ta_tinyscript_executor *state, uint32_t native);
/* new URL(url, base) and new URLSearchParams(init); the call's receiver is the new target. */
bool ta_url_construct(ta_tinyscript_executor *state, const ta_web_call *call);
/* Whether init is an iterable new URLSearchParams collects with the iteration driver: an object
 * other than an array, a URL or a URLSearchParams that has an @@iterator, or an exotic object. */
bool ta_params_iterates(ta_tinyscript_executor *state, ta_binary64 init);
/* The pair at index of a URLSearchParams's list as it is now, its name and value strings made, or of
 * a Headers' pairs (ta_headers_pair), for builtins/web.ts's forEach; present is false past its end.
 * A TypeError for a value that is neither. */
typedef struct { uint32_t index; bool present; ta_binary64 name, value; } ta_params_pair;
bool ta_params_entry(ta_tinyscript_executor *state, ta_binary64 params, ta_params_pair *entry);
/* builtin-fetch.c */
/* The pair at entry->index of a Headers' "sort and combine" (Fetch 5.2): the names in order, each
 * once with its values joined by ", ", but for set-cookie, whose values are a pair each. Read from
 * the list as it is now, as WebIDL's pair iterator and forEach do at each step; present is false
 * past its end. A TypeError for a value that is no Headers. */
bool ta_headers_pair(ta_tinyscript_executor *state, ta_binary64 headers, ta_params_pair *entry);
/* URL's and URLSearchParams's methods, getters, setters and statics, and a call of either without new. */
bool ta_url_method(ta_tinyscript_executor *state, const ta_web_call *call);

/* builtin-temporal.c */
/* Whether a native is one of Temporal's (its native-abi block), and one of its constructors. */
bool ta_temporal_native(uint32_t id);
bool ta_temporal_constructor(uint32_t id);
/* A Temporal native's call (receiver: this) or construction (receiver: the new target). */
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_temporal_call;
bool ta_temporal_method(ta_tinyscript_executor *state, const ta_temporal_call *call);
bool ta_temporal_construct(ta_tinyscript_executor *state, const ta_temporal_call *call);
/* A Temporal constructor's prototype and statics, on its function record. */
bool ta_temporal_constructor_properties(ta_tinyscript_executor *state, ta_record *record, uint32_t native);
/* The Temporal namespace on the intrinsic global, when the family is built. */
bool ta_temporal_build(ta_tinyscript_executor *state);
/* Temporal.Now.instant's result from the clock's reply on top of the stack (form TA_DATE_TEMPORAL). */
bool ta_temporal_from_clock(ta_tinyscript_executor *state);
/* ToPrimitive by a Temporal toString, toJSON, toLocaleString or valueOf found on the record. */
bool ta_temporal_primitive(ta_tinyscript_executor *state, const ta_primitive_call *call);

/* builtin-typedarray.c */
/* A typed array constructor's prototype over %TypedArray%.prototype (native is the constructor), its
 * handle pushed; the first, Uint8Array's, makes %TypedArray%.prototype. */
bool ta_typedarray_prototype(ta_tinyscript_executor *state, uint32_t native);
/* The methods and getters of %TypedArray%.prototype, and %TypedArray%.from and of. */
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_typedarray_call;
/* builtin-collection.c: FinalizationRegistry, constructed (receiver: new.target) or its methods. */
typedef struct { uint32_t id; ta_binary64 receiver; ta_native_arguments args; } ta_registry_call;
bool ta_finalization_construct(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_finalization_method(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_finalization_prototype(ta_tinyscript_executor *state);
/* builtin-disposable.c: DisposableStack and AsyncDisposableStack, constructed (receiver: new.target),
 * their methods but use, dispose and disposeAsync (builtins/disposable.ts), their disposed getters,
 * and the prototype of the one native names, pushed. */
bool ta_disposable_construct(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_disposable_method(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_disposable_prototype(ta_tinyscript_executor *state, uint32_t native);
/* The leaves of builtins/disposable.ts, privileged intrinsics: disp_list(stack, mode), a stack's
 * resources (taken when the mode says so), and disp_suppressed(error, suppressed). */
bool ta_disposable_list_intrinsic(ta_tinyscript_executor *state);
bool ta_disposable_suppressed_intrinsic(ta_tinyscript_executor *state);
/* shadow-realm.c: ShadowRealm, constructed (receiver: new.target), its importValue, and its prototype,
 * pushed; evaluate and a WrappedFunction's call run on its driver (ta_shadow_realm_start). */
bool ta_shadow_realm_construct(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_shadow_realm_method(ta_tinyscript_executor *state, const ta_registry_call *call);
bool ta_shadow_realm_prototype(ta_tinyscript_executor *state);
/* The [[Realm]] of a WrappedFunction, from its built-in closure's state. */
uint32_t ta_wrapped_function_realm(const ta_tinyscript_executor *state, ta_binary64 slots);
/* builtin-function.c: a WrappedFunction, as WrappedFunctionCreate makes one: a built-in closure over
 * WRAPPED_FUNCTION_CALL whose state is slots (its target and realm), over prototype (its realm's
 * %Function.prototype%), its length and name copied. Pushes it. */
typedef struct { ta_binary64 slots, prototype, length, name; } ta_wrapped_creation;
bool ta_make_wrapped_function(ta_tinyscript_executor *state, const ta_wrapped_creation *wrapped);
/* new Int8Array(...) and the others: the call's id is the constructor, its receiver the new target. */
bool ta_typedarray_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* The element type of a typed array constructor, or -1 for another native; and the constructor of
 * an element type (0 for none). */
int ta_typedarray_type(uint32_t native);
uint32_t ta_typedarray_constructor(unsigned type);
/* A typed array's [[TypedArrayName]]. */
const char *ta_typedarray_name(const ta_record *record);
bool ta_typedarray_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* [[Set]] of a numeric key on a typed array (10.4.5.5, TypedArraySetElement): the value converted by
 * ToNumber, or ToBigInt for a BigInt type, and stored when the key is a valid integer index; ignored
 * when it is not. */
bool ta_typedarray_store(ta_tinyscript_executor *state, ta_record *record, const ta_map_pair *pair);
/* OrdinarySet (10.1.9.2) of a property from target's chain onto receiver: *result is true or false,
 * or the setter to call (builtin-object.c), or ta_receiver_traps() when the receiver is a Proxy whose
 * getOwnPropertyDescriptor or defineProperty trap would run (builtins/proxy.ts runs them). */
typedef struct { ta_binary64 target, receiver; const ta_map_pair *property; } ta_set_request;
bool ta_set_property_on(ta_tinyscript_executor *state, ta_set_request request, ta_binary64 *result);
static inline ta_binary64 ta_receiver_traps(void);
/* The restartable native ARRAY_SET_LENGTH: an array's [[Set]] of length to an object (ArraySetLength,
 * 10.4.2.4), which an assignment plans as its setter so that both conversions can run guest code;
 * a TypeError when the set fails, else undefined pushed. */
bool ta_array_set_length_native(ta_tinyscript_executor *state, ta_binary64 array, ta_binary64 value);
/* OrdinarySet's define on a Proxy receiver (10.1.9.2 steps 2.c-e, proxy.c): down the levels with no
 * getOwnPropertyDescriptor or defineProperty trap, *receiver becomes the last target, or the first
 * proxy whose handler has either (its traps run); a revoked one is a TypeError. */
bool ta_proxy_define_target(ta_tinyscript_executor *state, ta_binary64 *receiver);
/* Whether value is a Proxy whose handler is a Proxy: its traps are read through the handler's get
 * trap. */
bool ta_proxy_handled_by_proxy(const ta_tinyscript_executor *state, ta_binary64 proxy);
/* Whether value is a Proxy or has one on its prototype chain (native.c); false in a session with none. */
bool ta_chain_has_proxy(const ta_tinyscript_executor *state, ta_binary64 value);
/* [[Get]], [[HasProperty]] or [[Set]] (the intrinsic) of a numeric key on a typed array (10.4.5.2,
 * 10.4.5.4, 10.4.5.5): its element, undefined or false for an index that is not valid, never the
 * prototype chain's; target is [[Set]]'s receiver. The result, or the value written, pushed. */
typedef struct { uint32_t intrinsic; ta_binary64 receiver, target, value; const ta_key *key; ta_accessor_call *call; } ta_typed_access;
bool ta_typedarray_access(ta_tinyscript_executor *state, const ta_typed_access *access);
/* TypedArraySetElement (10.4.5.16) of (O, index, value), true pushed: the restartable native
 * TYPEDARRAY_SET_ELEMENT, which [[Set]] plans (with call) when the value is an object, so that its
 * ToNumber or ToBigInt can run guest code. The index is checked after the conversion. */
bool ta_typed_set_element(ta_tinyscript_executor *state, ta_native_arguments args);
/* Whether a numeric key is a valid integer index of a typed array's record (IsValidIntegerIndex,
 * 10.4.5.14): an integer below its length; never "-0". */
bool ta_typed_valid_index(const ta_record *record, const ta_key *key);
/* [[Get]] of a numeric key (ta_numeric_key) on a typed array's record: its element, a BigInt made
 * for a BigInt type, or undefined for an index that is not valid. */
typedef struct { const ta_record *record; const ta_key *key; } ta_typed_element;
bool ta_typed_get(ta_tinyscript_executor *state, ta_typed_element element, uint64_t *value);
/* A typed array's element at an index below its length, pushed: a Number, or a BigInt for a BigInt
 * type, which allocates. */
bool ta_push_element(ta_tinyscript_executor *state, const ta_byte_box *box, size_t index);
/* What %TypedArray%.prototype's callback methods (visit-fast.c) read and write. ta_typed_length: a typed
 * array's element count (0 once detached), or -1 for a value that is no typed array.
 * ta_typed_read: Get of an index, undefined out of bounds or detached (a BigInt allocates).
 * ta_typed_write: TypedArraySetElement of an index (10.4.5.16). ta_typed_constructor: the
 * exemplar's intrinsic constructor, the default of TypedArraySpeciesCreate (23.2.4.1).
 * ta_typed_create: a new typed array of the type and length elements, with its type's prototype, pushed.
 * ta_typed_species_result: a species constructor's result checked (TypedArrayCreateFromConstructor,
 * 23.2.4.2, and the content type): a TypeError unless it is a typed array, not detached, of at least
 * length elements and of the exemplar's content type. */
typedef struct { ta_binary64 made, exemplar; double length; } ta_typed_species;
/* An element of a typed array: its index, and the value a write stores. */
typedef struct { ta_binary64 array; double index; ta_binary64 value; } ta_typed_slot;
double ta_typed_length(const ta_tinyscript_executor *state, ta_binary64 value);
bool ta_typed_read(ta_tinyscript_executor *state, const ta_typed_slot *slot, ta_binary64 *value);
bool ta_typed_write(ta_tinyscript_executor *state, const ta_typed_slot *slot);
ta_binary64 ta_typed_constructor(const ta_tinyscript_executor *state, ta_binary64 exemplar);
typedef struct { uint8_t type; double length; } ta_typed_shape;
bool ta_typed_create(ta_tinyscript_executor *state, const ta_typed_shape *shape);
bool ta_typed_species_result(ta_tinyscript_executor *state, const ta_typed_species *species);
/* Whether new TA(source) iterates source (23.2.5.1.4): an object that is no typed array and no
 * ArrayBuffer, with an @@iterator on its chain, other than an Array (whose values the array-like path
 * reads as its iterator would). */
/* slice's start and count (23.2.3.27, steps 1 to 13), the receiver validated; and whether a typed
 * array's TypedArraySpeciesCreate is its intrinsic constructor by plain reads: its constructor and
 * that constructor's @@species, %TypedArray%'s getter (the native's case). */
typedef struct { double start, count; } ta_typed_range;
/* Asks the restartable native's caller to run a slice's species constructor and copy as taSlice in
 * bytecode, from range (ta_visit_slice_run); false outside a restartable native. */
bool ta_replay_slice(ta_tinyscript_executor *state, ta_typed_range range);
bool ta_typed_slice_range(ta_tinyscript_executor *state, const ta_typedarray_call *call, ta_typed_range *range);
bool ta_typed_default_species(ta_tinyscript_executor *state, ta_binary64 exemplar);
bool ta_typed_iterates(ta_tinyscript_executor *state, ta_binary64 source);
/* visit-fast.c: whether iterating source with method reads its elements in order as the array-like
 * path does (a dense array or a typed array with the intrinsic @@iterator and next). */
bool ta_visit_plain_iteration(ta_tinyscript_executor *state, ta_binary64 source, ta_binary64 method);
/* A BigInt of an element's 64 bits, read as two's complement for BigInt64 (type), pushed. */
bool ta_push_bigint_bits(ta_tinyscript_executor *state, uint64_t bits, uint8_t type);
/* The Uint8Array a value is, or NULL. */
ta_byte_box *ta_byte_array_at(const ta_tinyscript_executor *state, ta_binary64 value);
/* IsTypedArrayFixedLength: false for a length-tracking view, and for a view over a resizable
 * ArrayBuffer (a growable SharedArrayBuffer cannot shrink, so a fixed view over one is fixed). */
bool ta_typed_fixed_length(const ta_tinyscript_executor *state, ta_binary64 value);
/* The ArrayBuffer or SharedArrayBuffer a value is, or NULL. */
ta_buffer_box *ta_buffer_at(const ta_tinyscript_executor *state, ta_binary64 value);
/* Makes the ArrayBuffer of a typed array's store when the view has none yet; nothing is left pushed. */
bool ta_view_buffer(ta_tinyscript_executor *state, ta_binary64 view);
/* Whether a value is a typed array whose ArrayBuffer is detached, and the TypeError reading or
 * writing its elements gives (IsTypedArrayOutOfBounds, IsDetachedBuffer). */
bool ta_detached_view(const ta_tinyscript_executor *state, ta_binary64 value);
bool ta_detached_error(ta_tinyscript_executor *state);
/* A shared memory block as a new TA_OBJECT_SHARED handle holding the reference the caller took,
 * pushed; the session is marked as holding shared memory (d-shared-memory). ta_release_shared gives
 * a handle's block back when the handle is TA_OBJECT_SHARED, and does nothing otherwise. */
bool ta_new_shared(ta_tinyscript_executor *state, ta_tinyscript_shared_block *block);
void ta_release_shared(ta_tinyscript_executor *state, uint32_t id);
bool ta_immutable_error(ta_tinyscript_executor *state);
/* A new Uint8Array of length zero bytes with the prototype (Uint8Array.prototype when it is not an
 * object), pushed; its record, or NULL when it failed (a RangeError for a length out of range). */
ta_byte_box *ta_new_byte_array(ta_tinyscript_executor *state, double length, ta_binary64 prototype);
/* Uint8Array's Base64 and hex natives (builtin-base64.c): whether an id is one, its call, and their
 * installation on the constructor (fromBase64, fromHex) or on Uint8Array.prototype (the rest). */
bool ta_base64_native(uint32_t id);
bool ta_base64_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
bool ta_base64_install(ta_tinyscript_executor *state, ta_record *record, bool constructor);
/* A Uint8Array's elements joined by commas, pushed: Array.prototype.toString's answer for it. */
bool ta_typedarray_text(ta_tinyscript_executor *state, const ta_record *record);
/* A typed array constructor's and its prototype's BYTES_PER_ELEMENT (native is the constructor). */
bool ta_bytes_per_element(ta_tinyscript_executor *state, ta_record *record, uint32_t native);
/* The bytes of a store, a string object's or a shared block's; NULL for none. */
uint8_t *ta_store_data(const ta_tinyscript_executor *state, uint32_t store);
/* ToNumber (a TypeError for a BigInt), ToIntegerOrInfinity and ToIndex (undefined as 0, a RangeError
 * past 2^53 - 1) of a value, as the typed arrays convert their arguments; a conversion needing guest
 * code goes through the replay driver. */
bool ta_number_of(ta_tinyscript_executor *state, ta_binary64 value, double *number);
bool ta_integer_of(ta_tinyscript_executor *state, ta_binary64 value, double *integer);
bool ta_index_of(ta_tinyscript_executor *state, ta_binary64 value, double *index);
/* The shared block a store is (a TA_OBJECT_SHARED handle), or NULL. */
ta_tinyscript_shared_block *ta_shared_store(const ta_tinyscript_executor *state, uint32_t store);
/* SharedArrayBuffer (25.2): its prototype, its handle pushed; new SharedArrayBuffer(length,
 * options), the call's receiver the new target; its methods and getters, and a call without new. A
 * shared copy of a SharedArrayBuffer's block in a new SharedArrayBuffer, pushed (structuredClone). */
bool ta_sharedarraybuffer_prototype(ta_tinyscript_executor *state);
bool ta_sharedarraybuffer_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call);
bool ta_sharedarraybuffer_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
bool ta_sharedarraybuffer_share(ta_tinyscript_executor *state, ta_binary64 source);
/* The block a host's id names as a new SharedArrayBuffer, pushed; false (no error) when the host has
 * none. The block a SharedArrayBuffer value holds, or NULL for any other value. */
bool ta_shared_buffer_open(ta_tinyscript_executor *state, uint64_t id);
const ta_tinyscript_shared_block *ta_shared_buffer_of(const ta_tinyscript_executor *state, ta_binary64 value);
/* A new block from the executor's shared memory as a TA_OBJECT_SHARED handle, in *store: UNSUPPORTED
 * on an executor without shared memory, a RangeError when the host refuses. ta_open_shared: the
 * block of a host's id, one more reference, in *store; false (no error) when the host has none. */
bool ta_new_shared_block(ta_tinyscript_executor *state, const ta_tinyscript_shared_request *request, uint32_t *store);
bool ta_open_shared(ta_tinyscript_executor *state, uint64_t id, uint32_t *store);
/* A shared block's length, read, and raised to length (atomics.c): false when length is below the
 * current one, which stays. */
size_t ta_shared_length(const ta_tinyscript_shared_block *block);
bool ta_shared_grow(ta_tinyscript_shared_block *block, size_t length);
/* Atomics' functions, and the Atomics namespace on the global object (atomics.c). */
bool ta_atomics_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
bool ta_atomics_namespace(ta_tinyscript_executor *state, ta_record *global);
/* Atomics' host requests (atomics-host.c, the host protocol): atomics.wait, atomics.waitAsync
 * and atomics.notify. The arguments after the block are values: the byte index, then the size, the
 * expected value, the timeout and waitAsync's async id (state->next_request when asking), or the
 * count. waitAsync's settle (ta_promise_with_settle) goes into pending_requests under its async id,
 * and its request takes the id after it. ta_atomics_reply checks a reply's value and turns it into
 * the call's result in *value; INVALID refuses it and changes nothing. */
enum { TA_ATOMICS_WAIT = 1, TA_ATOMICS_WAITASYNC, TA_ATOMICS_NOTIFY };
typedef struct { uint8_t method; uint64_t block; const ta_binary64 *values; uint32_t count; ta_binary64 settle; } ta_atomics_request;
bool ta_atomics_ask_host(ta_tinyscript_executor *state, const ta_atomics_request *request);
ta_tinyscript_status ta_atomics_reply(ta_tinyscript_executor *state, ta_binary64 *value);
/* waitAsync's result, {async, value}, made in *value from its value. */
bool ta_atomics_result(ta_tinyscript_executor *state, bool queued, ta_binary64 *value);
/* ArrayBuffer.prototype, its handle pushed. */
bool ta_arraybuffer_prototype(ta_tinyscript_executor *state);
/* new ArrayBuffer(length, options); the call's receiver is the new target. */
bool ta_arraybuffer_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* ArrayBuffer's methods, getters and isView, and a call of it without new. */
bool ta_arraybuffer_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* new Proxy(target, handler) (proxy.c, d-proxy-slice), pushed. */
bool ta_proxy_construct(ta_tinyscript_executor *state, ta_native_arguments args);
/* DataView.prototype, its handle pushed. */
bool ta_dataview_prototype(ta_tinyscript_executor *state);
/* new DataView(buffer, byteOffset, byteLength); the call's receiver is the new target. */
bool ta_dataview_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* DataView's methods and getters, and a call of it without new. */
bool ta_dataview_method(ta_tinyscript_executor *state, const ta_typedarray_call *call);
/* OrdinaryToPrimitive (7.1.1.1) of an object by its toString and valueOf natives, as ToPrimitive with
 * a hint finds them; a text result is made a string. */
bool ta_ordinary_primitive(ta_tinyscript_executor *state, ta_binary64 *value, ta_primitive_hint hint);

/* builtin-regexp.c */
/* A RegExp object's regexp field: its image descriptor's offset, or, for one made at run time, this
 * bit and the handle of its entry, an array the collector marks through the object. */
static const uint32_t TA_REGEXP_RUNTIME = UINT32_C(1) << 31;
/* What ta_regexp_fact reads of a RegExp: its source and flags text (tagged strings), and its
 * ta_regexp_flag set (a tagged number). */
enum ta_regexp_fact { TA_REGEXP_FACT_SOURCE, TA_REGEXP_FACT_FLAGS, TA_REGEXP_FACT_SET };
uint64_t ta_regexp_fact(const ta_tinyscript_executor *state, uint32_t regexp, enum ta_regexp_fact fact);
/* A RegExp's descriptor ([[RegExpMatcher]]), 0 for any other value. */
uint32_t ta_regexp_descriptor(ta_tinyscript_executor *state, ta_binary64 value);
/* A reloaded session's RegExps (offload.c). The programs of a realm's cache (cache, its
 * TA_WELL_KNOWN_REGEXP_CACHE), or with cache 0 of every RegExp made at run time, each checked as an
 * image's are with scratch lent; with no scratch, room raised to the most a check of them needs (0:
 * none was made at run time). INVALID for a program the VM may not run, LIMIT for scratch short of
 * room. Then each realm's cache's notes of the other engine's field epochs cleared. */
typedef struct { uint32_t cache; ta_buffer scratch; size_t room; } ta_regexp_reload;
ta_tinyscript_status ta_regexp_reload_programs(ta_tinyscript_executor *state, ta_regexp_reload *reload);
ta_tinyscript_status ta_regexp_reload_notes(ta_tinyscript_executor *state, uint32_t cache);
/* interpreter.c: whether a RegExp record's exec is the built-in, read through no guest code: its only
 * own property is lastIndex and its prototype the realm's RegExp.prototype, whose exec is built in
 * (remembered until a prototype is written). */
bool ta_plain_regexp(ta_tinyscript_executor *state, ta_binary64 receiver);
/* The image descriptor of a RegExp whose program has a DFA (its classes), else 0. */
uint32_t ta_regexp_automaton(const ta_tinyscript_executor *state, uint32_t regexp);
/* get RegExp.prototype.flags on an object that is no RegExp (22.2.6.4): the letters of its flag
 * properties that are true, each read with Get; a getter or a Proxy trap among them is refused. */
bool ta_regexp_object_flags(ta_tinyscript_executor *state, ta_binary64 receiver, uint64_t *bits);
bool ta_regexp_prototype(ta_tinyscript_executor *state);
bool ta_regexp_object(ta_tinyscript_executor *state);
/* RegExpCreate(pattern, undefined) of the string on top of the stack, compiled at run time through the
 * session's cache: the entry word regexp_new takes, pushed. */
bool ta_regexp_uncompiled(ta_tinyscript_executor *state);
/* RegExp(pattern, flags) (22.2.4.1), called (new_target undefined) or constructed; pushes the result. */
typedef struct { ta_binary64 new_target, pattern, flags; } ta_regexp_construction;
bool ta_regexp_construct(ta_tinyscript_executor *state, const ta_regexp_construction *call);
/* The RegExp legacy features (Annex B): the constructor's accessors (input, lastMatch, ... $1 to
 * $9), and a call of one of their getters or input's setter. */
bool ta_regexp_legacy_install(ta_tinyscript_executor *state, ta_record *constructor);
bool ta_regexp_legacy(ta_tinyscript_executor *state, const ta_method_call *call);
/* RegExpCreate(pattern, flags) (22.2.3.1): a RegExp of %RegExp.prototype%, pushed. */
bool ta_regexp_create(ta_tinyscript_executor *state, ta_binary64 pattern, ta_binary64 flags);
/* A RegExp method by native id, and String.prototype.search. */
bool ta_regexp_method(ta_tinyscript_executor *state, const ta_method_call *call);
/* The privileged leaf intrinsics of builtins/regexp-protocol.ts (d-bc-builtins): regexp_compose and
 * the RegExp protocol's own, their arguments on top of the stack, replaced by the answer. */
bool ta_regexp_leaf(ta_tinyscript_executor *state, uint32_t intrinsic);
/* A replace with a replacement function, for rxReplaceFound (builtins/regexp-protocol.ts): the text S (a string,
 * given) and an internal array of each call's arguments, found in C and both left on the stack;
 * position_at is the position's index among a call's arguments. all is replaceAll's. Not started
 * (nothing pushed) where guest code would find the matches: a receiver that is no string, a pattern
 * that is a Symbol or an object other than a RegExp with its built-in exec, flags and @@replace. */
typedef struct { ta_binary64 text, calls; uint32_t position_at; bool all, started; } ta_replace_matches;
bool ta_regexp_replace_matches(ta_tinyscript_executor *state, ta_binary64 regexp, ta_replace_matches *matches);
/* String.prototype.replace and replaceAll: call's receiver and argument (the pattern). */
bool ta_string_replace_matches(ta_tinyscript_executor *state, const ta_method_call *call, ta_replace_matches *matches);
/* The built-in exec of op's left on its right, from the register machine; false when it leaves the
 * call to the general path. For test, whose driver reads only whether the result is an object or
 * null, a match gives the RegExp itself in place of the match array, which nobody else sees. */
typedef enum { TA_REGEXP_EXEC_ARRAY, TA_REGEXP_EXEC_FOR_TEST } ta_regexp_exec_use;
bool ta_bc_regexp_exec(ta_tinyscript_executor *state, ta_bc_binary_op *op, ta_regexp_exec_use use);
/* String.prototype.match of op's right (a string) with op's left, answered as ta_bc_regexp_exec answers
 * it when RegExp.prototype[@@match] would read nothing a guest sees; false leaves it to the protocol. */
bool ta_regexp_string_match(ta_tinyscript_executor *state, ta_bc_binary_op *op);
/* The kinds of a resume object (hot.pending): its first field. */
enum { TA_PENDING_REGEXP = 1 };
/* hot.pending_error while a native is paused: the run that paused ends, and the next run of the
 * session finishes the native before it goes on (ta_executor_run). */
enum { TA_ERROR_PAUSED = 0x7FFFFFFF };
/* hot.pending_error while a native throws a value it made (ta_throw_pending): the value is on top of
 * the value stack, and the run throws it as it is. */
enum { TA_ERROR_THROW_VALUE = 0x7FFFFFFE };
/* hot.pending_error while the promise driver of a drain asks for its next job (ta_promise_take): the
 * run loop, which alone knows the fuel left, gives it the job or ends the drain (ta_promise_next). */
enum { TA_ERROR_JOB_TAKE = 0x7FFFFFFD };
/* A drain starts a job only while a share of the run's fuel is left (d-jobs-between-events): a run
 * that would run out ends between jobs, the export's outcome returned and the jobs not started kept
 * queued. An eighth: a job is a reaction, far smaller than a run (1,000,000 for the datamodel's), so
 * an eighth starts almost every job that can finish, and leaves seven eighths for the export and the
 * jobs before it. */
enum { TA_PROMISE_RESERVE_SHARE = 8 };
/* A paused call: the native, its receiver and arguments, and whether its caller wanted the result
 * as a truth (a bound @@hasInstance). */
typedef struct { ta_method_call call; bool truth_result; } ta_pending_call;
/* The pausable kernels run between these (native.c, builtin-string.c). */
void ta_native_journal_begin(ta_tinyscript_executor *state);
void ta_native_journal_end(ta_tinyscript_executor *state);
/* Records the paused call in the resume object a kernel left; false, for the run loop to stop. */
bool ta_pending_record(ta_tinyscript_executor *state, const ta_pending_call *call);
/* Reads the paused call back and readies its replay. */
bool ta_pending_replay(ta_tinyscript_executor *state, ta_pending_call *call);
/* The next step of a RegExp String Iterator: sets its current and done, as ta_iterator_advance. */
bool ta_regexp_string_next(ta_tinyscript_executor *state, ta_iterator *iterator);
/* Whether a RegExp String Iterator's next step calls its matcher's exec of the program's (which
 * ta_regexp_string_next declines with no error): a step runs rxIteratorStep in bytecode instead. */
bool ta_regexp_string_guest(ta_tinyscript_executor *state, const ta_iterator *iterator);
/* That step, rxIteratorStep: the match, or the done marker, as ta_array_step_start's value answer. */
bool ta_regexp_step_start(ta_tinyscript_executor *state, ta_binary64 iterator);
/* ToString(Get(R, "flags")) read as flag bits (ta_regexp_flag) and TA_REGEX_FLAGS_*. */
bool ta_regexp_flags(ta_tinyscript_executor *state, ta_binary64 regexp, uint32_t *flags);
/* The flag accessors of RegExp.prototype in the order the flags getter reads them (22.2.6.4), with
 * the letter each gives. */
extern const char *const ta_regexp_flag_names[TA_REGEX_FLAG_GETTERS];
extern const uint8_t ta_regexp_flag_letters[TA_REGEX_FLAG_GETTERS];
/* A string's units from start to end. */
typedef struct {
    double input;
    uint32_t start, end;
} ta_regexp_range;
/* The range's text, pushed as a string. */
bool ta_regexp_substring(ta_tinyscript_executor *state, const ta_regexp_range *range);
/* AdvanceStringIndex (22.2.7.3) below 2^32. */
uint32_t ta_regexp_advance(ta_bytes units, uint32_t index, bool unicode);
/* CreateRegExpStringIterator (22.2.9.1) over the matcher and the input string, pushed. */
typedef struct { ta_binary64 matcher; double input; bool global, full_unicode; } ta_regexp_iteration;
bool ta_regexp_string_iterator(ta_tinyscript_executor *state, const ta_regexp_iteration *iteration);
/* Whether the C path answers a call of RegExp.prototype's @@search, @@match, @@replace, @@split or
 * @@matchAll, of its flags getter or of %RegExpStringIteratorPrototype%.next (call's id and receiver): *plain false where a step runs guest code (a
 * custom exec, a guest accessor, a Proxy, a species constructor), which runs in bytecode
 * (builtins/regexp-protocol.ts). */
bool ta_regexp_protocol_plain(ta_tinyscript_executor *state, const ta_method_call *call, bool *plain);

/* builtin-symbol.c */
bool ta_read_symbol(const ta_tinyscript_executor *state, double ref, ta_symbol *out);
bool ta_symbol_operation(ta_tinyscript_executor *state, uint32_t intrinsic);
bool ta_private_name(ta_tinyscript_executor *state);
/* The private name a value holds, or NULL: a pointer valid until the next allocation. */
const ta_symbol *ta_private_symbol(const ta_tinyscript_executor *state, ta_binary64 value);
/* property.c: private elements. A private name's element as a property key: hidden and
 * private_name, so no reflection lists it. */
bool ta_private_key(ta_tinyscript_executor *state, ta_binary64 name, ta_key *key);
/* PrivateFieldAdd, and PrivateMethodOrAccessorAdd of a brand (ECMA-262 7.3.31, 7.3.32, with
 * proposal-nonextensible-applies-to-private's ? IsExtensible(O) first): the element defined on the
 * receiver; a TypeError when it is not extensible or has it already. A Proxy's IsExtensible runs its
 * trap: builtins/object.ts's objPrivateAdd answers it, then calls ta_private_add, so for a Proxy
 * this is a call of that built-in, which pushes nothing. */
bool ta_private_define(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_map_pair *element);
/* The element added to an object whose IsExtensible is known: a TypeError when it has it already. */
bool ta_private_add(ta_tinyscript_executor *state, ta_binary64 receiver, const ta_map_pair *element);
/* A private method or accessor of a class (ClassElementEvaluation): installed on its home object
 * (the prototype, or the class for a static one) under its name, which its brand then names. */
typedef struct { ta_binary64 home, name, method; uint32_t accessor; } ta_private_definition;
bool ta_private_method(ta_tinyscript_executor *state, const ta_private_definition *definition);
/* PrivateGet, PrivateSet and `#x in o` (ECMA-262 7.3.33, 7.3.34, 13.10.1) for the property
 * intrinsics: a getter or setter to call is planned in call. */
typedef struct { uint32_t intrinsic; ta_binary64 receiver, name, value; } ta_private_request;
bool ta_private_access(ta_tinyscript_executor *state, const ta_private_request *request, ta_accessor_call *call);

/* builtin-global.c */
bool ta_invoke_escape(ta_tinyscript_executor *state, ta_escape_operation operation, ta_binary64 argument);
bool ta_global_object(ta_tinyscript_executor *state);
bool ta_intrinsic_global(ta_tinyscript_executor *state);
bool ta_global_own(const ta_tinyscript_executor *state, const ta_key *key, uint64_t *value);
bool ta_binding_key(const ta_tinyscript_executor *state, const ta_record *record, const ta_key *key);
ta_record *ta_writable_namespace(ta_tinyscript_executor *state, const ta_record *record, const ta_key *key);
/* Every intrinsic at once, for the image heap (ta_build_image). */
bool ta_build_intrinsics(ta_tinyscript_executor *state);
/* The intrinsic family a well-known slot belongs to (TA_FAMILY_*), or 0 for one every image builds
 * (d-intrinsic-families), and the families the running image left unbuilt. */
unsigned ta_well_known_family(unsigned id);
unsigned ta_unbuilt_families(const ta_tinyscript_executor *state);
/* The script environment's markers: a name declared with var, or by a function declaration (whose
 * value the global object holds and which declaration instantiation makes again on a wake); any
 * other entry is a lexical binding, ta_tag_prefix(0) while uninitialized. */
static inline uint64_t ta_var_marker(void) { return ta_tag_prefix(0) | 1; }
static inline uint64_t ta_function_marker(void) { return ta_tag_prefix(0) | 2; }
static inline bool ta_environment_lexical(uint64_t entry)
{
    return entry != ta_var_marker() && entry != ta_function_marker();
}
bool ta_script_environment(ta_tinyscript_executor *state);
bool ta_read_intrinsic_binding(ta_tinyscript_executor *state);
bool ta_constructor_original(ta_tinyscript_executor *state);
bool ta_static_original(ta_tinyscript_executor *state);
/* A static function of Date, JSON or Reflect: its owner's first letter and its native id (d-patched-builtins). */
typedef struct {
    char owner;
    uint32_t id;
} ta_static_member;
bool ta_static_live(const ta_tinyscript_executor *state, ta_static_member member, uint64_t live[2]);
/* A replaced static's call: the live owner and value, the native it replaced, the intrinsic's
 * argument count on the stack, and how many of them the call wrote (the rest are padding). */
typedef struct {
    uint64_t live[2];
    uint32_t id;
    unsigned count;
    unsigned written;
} ta_static_call;
bool ta_call_live_static(ta_tinyscript_executor *state, ta_static_call call);
bool ta_global_binding(ta_tinyscript_executor *state, uint32_t intrinsic);

/* Small helpers the run loop and the built-ins inline. */

/* The value stack. */

static inline double ta_pop(ta_tinyscript_executor *invocation)
{
    ta_hot_state *hot = ta_hot(invocation);
    return hot->values[--hot->value_count].number;
}

static inline bool ta_push_slot(ta_tinyscript_executor *invocation, ta_binary64 value)
{
    ta_hot_state *hot = ta_hot(invocation);
    if (hot->value_count == TA_VALUE_DEPTH) {
        hot->status = TA_TINYSCRIPT_LIMIT;
        return false;
    }
    hot->values[hot->value_count++] = value;
    return true;
}

static inline bool ta_push(ta_tinyscript_executor *invocation, double value)
{
    return ta_push_slot(invocation, (ta_binary64){.number = value});
}

/* The value `depth` entries below the top, 0 being the top; the caller knows it is there. */
static inline ta_binary64 *ta_peek(ta_tinyscript_executor *invocation, uint32_t depth)
{
    ta_hot_state *hot = ta_hot(invocation);
    return &hot->values[hot->value_count - 1 - depth];
}

static inline ta_binary64 ta_pop_slot(ta_tinyscript_executor *invocation)
{
    ta_hot_state *hot = ta_hot(invocation);
    return hot->values[--hot->value_count];
}

static inline uint32_t ta_stack_depth(const ta_tinyscript_executor *invocation)
{
    return ta_hot_view(invocation)->value_count;
}

/* The values from `base` to the top, for a built-in that reads its arguments in place. */
static inline ta_binary64 *ta_stack_at(ta_tinyscript_executor *invocation, uint32_t base)
{
    return &ta_hot(invocation)->values[base];
}

static inline void ta_drop(ta_tinyscript_executor *invocation, uint32_t count)
{
    ta_hot(invocation)->value_count -= count;
}

/* Errors. */

static inline bool ta_runtime_error(ta_tinyscript_executor *invocation, ta_tinyscript_status status)
{
    ta_hot(invocation)->status = status;
    return false;
}

/* Return through C helpers before transferring guest control. A caller of
 * a failed conversion must never resume midway through the old operation. */
static inline bool ta_language_error(ta_tinyscript_executor *state, unsigned kind, const char *message)
{
    ta_hot_state *hot = ta_hot(state);
    hot->pending_error = kind;
    hot->error_message = message;
    return false;
}

/* Throws value, which the native made (a DOMException): it waits on top of the value stack until the
 * run unwinds with it. */
static inline bool ta_throw_pending(ta_tinyscript_executor *state, ta_binary64 value)
{
    if (!ta_push_slot(state, value)) return false;
    ta_hot(state)->pending_error = TA_ERROR_THROW_VALUE;
    return false;
}

/* Ends the invocation as unsupported, with `reason` (a static string) as the outcome's message
 * (d-unsupported-reason). Out of line and cold: only refusals call it. */
bool ta_unsupported(ta_tinyscript_executor *state, const char *reason);
bool ta_source_constructor(ta_binary64 value);
bool ta_refuse_source_constructor(ta_tinyscript_executor *state);
/* A failed ta_own_source_for: a module namespace object refused by the path's name (namespace.c). */
bool ta_own_source_refused(ta_tinyscript_executor *state, ta_binary64 receiver, const char *path);
bool ta_module_namespace_integrity(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t method);
/* A namespace's own properties (namespace.c, d-namespace-object): [[GetOwnProperty]]'s attributes,
 * [[Get]] of a converted key (an export read live; an uninitialized one throws) and its keys. */
ta_own_attributes ta_module_namespace_attributes(const ta_tinyscript_executor *state, ta_key_query query,
                                                 ta_property_flags *flags);
bool ta_module_namespace_get(ta_tinyscript_executor *state, ta_key_query query);
bool ta_module_namespace_keys(ta_tinyscript_executor *state, ta_binary64 receiver, uint32_t op);

/* Handles and allocation.
 *
 * A session's handles count up from 1; the image's (its intrinsics, built at prepare into a heap
 * every session of the image reads) from TA_IMAGE_BASE + 1. An image handle the session has
 * changed names the session's copy instead (ta_writable_record). */
enum { TA_IMAGE_BASE = 1u << 30 };
/* Literal references of code compiled at run time (linked.c, d-linked-images) start here: above
 * every image handle (an image heap stays below TA_LINKED_BASE - TA_IMAGE_BASE objects), so the
 * program's literals, its image heap and its linked images' literals never meet. */
enum { TA_LINKED_BASE = 0x60000000, TA_LINKED_RANGE_END = 0x7F000000 }; /* The range ends below every other reference. */
/* The built-ins' literals (builtins.c, d-bc-builtins) take the rest, up to INT32_MAX: no session ever
 * holds them alive, since the built-ins' module is static. */
enum { TA_BUILTINS_LITERAL_BASE = TA_LINKED_RANGE_END };
/* Which data section a non-negative literal reference names: the program's own module, code
 * compiled at run time, or the static built-ins' module. */
static inline bool ta_program_literal_ref(double reference)
{
    return reference >= 0 && reference < (double)TA_LINKED_BASE;
}

static inline bool ta_linked_literal_ref(double reference)
{
    return reference >= (double)TA_LINKED_BASE && reference < (double)TA_LINKED_RANGE_END;
}

static inline bool ta_builtins_literal_ref(double reference)
{
    return reference >= (double)TA_BUILTINS_LITERAL_BASE && reference <= (double)INT32_MAX;
}
/* The built-ins' data from reference on, and the UTF-16 units of the literal at reference; false for a
 * reference below TA_BUILTINS_LITERAL_BASE or past their data. */
bool ta_builtins_data(uint32_t reference, ta_bytes *data);
bool ta_builtins_literal(uint32_t reference, ta_bytes *units);

/* An image handle (the session's copy, once it made one), or an id that names no object. */
/* The image's own record of an image handle, ignoring the session's copy; NULL for any other id. */
const ta_record *ta_image_original_record(const ta_tinyscript_executor *state, uint32_t id);
ta_object *ta_image_object_at(const ta_tinyscript_executor *state, double id, ta_object_kind kind);
/* The session handle of the copy of an image handle, or 0. */
uint32_t ta_image_copy(const ta_tinyscript_executor *state, uint32_t id);

static inline ta_object *ta_session_object_at(const ta_tinyscript_executor *state, uint32_t id, ta_object_kind kind)
{
    const ta_hot_state *hot = ta_hot_view(state);
    if (__builtin_expect(id >= 1 && id <= hot->object_count, 1)) {
        const ta_object *slot = hot->objects - id;
        return slot->kind == kind ? (ta_object *)(uintptr_t)slot : NULL;
    }
    if (__builtin_expect(!(hot->override_mask >> (id & 63u) & 1u) && id > TA_IMAGE_BASE && id - TA_IMAGE_BASE <= hot->image_count, 1)) {
        const ta_object *slot = hot->image_top - (id - TA_IMAGE_BASE);
        return slot->kind == kind ? (ta_object *)(uintptr_t)slot : NULL;
    }
    return ta_image_object_at(state, (double)id, kind);
}

static inline ta_object *ta_object_at(const ta_tinyscript_executor *state, double id, ta_object_kind kind)
{
    const ta_hot_state *hot = ta_hot_view(state);
    if (__builtin_expect(id >= 1 && id <= (double)UINT32_MAX, 1)) {
        uint32_t integer = (uint32_t)id;
        if (__builtin_expect((double)integer == id, 1)) {
            if (__builtin_expect(integer <= hot->object_count, 1)) {
                const ta_object *slot = hot->objects - integer;
                return slot->kind == kind ? (ta_object *)(uintptr_t)slot : NULL;
            }
            if (__builtin_expect(!(hot->override_mask >> (integer & 63u) & 1u) && integer > TA_IMAGE_BASE && integer - TA_IMAGE_BASE <= hot->image_count, 1)) {
                const ta_object *slot = hot->image_top - (integer - TA_IMAGE_BASE);
                return slot->kind == kind ? (ta_object *)(uintptr_t)slot : NULL;
            }
        }
    }
    return ta_image_object_at(state, id, kind);
}

/* A string in the heap, by the negated handle every string made at run time has, inline; the
 * shared names, single code points and literals, all far below -2^30, in object.c. */
static inline bool ta_string_view_at(const ta_tinyscript_executor *invocation, double reference, ta_string_view *view)
{
    if (__builtin_expect(reference < 0 && reference > -(double)(UINT32_C(1) << 30), 1)) {
        const ta_object *object = ta_object_at(invocation, -reference, TA_OBJECT_STRING);
        if (!object) return false;
        if (object->flags & TA_OBJECT_FLAT) {
            view->units = (ta_bytes){object->value.string.data, object->value.string.length};
            view->storage = NULL;
        } else {
            ta_buffer *storage = object->value.string.storage;
            view->units = (ta_bytes){storage->data, object->value.string.length};
            view->storage = storage;
        }
        return true;
    }
    return ta_string_view_beyond(invocation, reference, view);
}

/* The slot of a session handle the caller has checked (at most object_count), of any kind. */
static inline ta_object *ta_handle_slot(const ta_tinyscript_executor *state, uint32_t id)
{
    return ta_hot_view(state)->objects - id;
}

/* Side tables indexed by handle (a visited bitmap) take ta_handle_index(id), which is below
 * ta_handle_bound: the image's handles first, then the session's; 0 for no handle. */
uint32_t ta_handle_bound(const ta_tinyscript_executor *state);
uint32_t ta_handle_index(const ta_tinyscript_executor *state, double id);

/* The arena payloads are allocated from. */
static inline ta_arena *ta_heap_arena(ta_tinyscript_executor *state)
{
    return &ta_hot(state)->managed;
}

static inline const ta_bigint *ta_bigint_at(const ta_tinyscript_executor *state, double id)
{
    const ta_object *slot = ta_object_at(state, id, TA_OBJECT_BIGINT);
    return slot ? slot->value.bigint : NULL;
}

static inline bool ta_store_object(ta_tinyscript_executor *invocation, ta_object object)
{
    /* Payloads grow up and stable handle slots grow down. Adding a handle
     * only reserves its own slot. Live payloads and pointers never move. */
    ta_hot_state *hot = ta_hot(invocation);
    uint32_t id = hot->free_head;
    if (id) {
        hot->free_head = hot->objects[-(ptrdiff_t)id].value.next_free;
        if (hot->importing_data) object.kept_next = hot->free_head;
    } else {
        if (hot->object_count == TA_IMAGE_BASE - 1 || !ta_arena_lower_top(&hot->managed, sizeof object))
            return ta_runtime_error(invocation, TA_TINYSCRIPT_LIMIT);
        id = ++hot->object_count;
    }
    hot->objects[-(ptrdiff_t)id] = object;
    if (object.kind == TA_OBJECT_RECORD) object.value.ordinary.record->identity = id;
    /* An array's zero prototype is the running realm's Array.prototype: one a guest realm's built-in
     * makes names its realm's, so that another realm reads it as an array of that realm (p4-realms). */
    else if (object.kind == TA_OBJECT_ARRAY && !object.value.array->prototype.bits) ta_realm_array_prototype(invocation, object.value.array);
    double handle = id;
    return ta_push(invocation, (object.kind == TA_OBJECT_STRING || object.kind == TA_OBJECT_CLOSURE || object.kind == TA_OBJECT_BOUND_FUNCTION) ? -handle : handle);
}

static inline ta_binary64 ta_pack_value(uint8_t kind, double scalar)
{
    if (kind == TA_NUMBER)
        return (ta_binary64){.number = scalar == scalar ? scalar : ta_binary64_nan()};
    return (ta_binary64){.bits = ta_tag_prefix(kind) | (uint32_t)(int32_t)scalar};
}

static inline ta_binary64 ta_receiver_traps(void) { return ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET); }

static inline double ta_unpack_scalar(ta_binary64 word)
{
    if (ta_tag_kind(word.bits) == TA_NUMBER) return word.number;
    return (double)(int32_t)(uint32_t)word.bits;
}

static inline ta_ordered_table *ta_table_at(const ta_tinyscript_executor *state, double ref, uint8_t type)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_TABLE);
    if (!slot) return NULL;
    ta_ordered_table *table = slot->value.table;
    return table->weak == ta_weak_collection_type(type) &&
        table->mapped == (type == TA_MAP || type == TA_WEAK_MAP) ? table : NULL;
}

/* Whether a compiled call of a method of the Map or Set (kind TA_MAP or TA_SET) may run its intrinsic:
 * the table has no own properties, and its prototype's methods were found to be the built-in ones
 * since the last prototype write (ta_collection_call). */
static inline bool ta_collection_plain(const ta_tinyscript_executor *state, const ta_ordered_table *table, uint8_t kind)
{
    const ta_hot_state *hot = ta_hot_view(state);
    return table->properties == 0 && hot->collection_plain[kind == TA_SET] == hot->field_epoch;
}

/* Where a Map's, a Set's, a WeakMap's, a WeakSet's or a WeakRef's properties record is named (0 for
 * none yet, ta_collection_properties): its table's field or its handle's; NULL for another value. */
static inline uint32_t *ta_side_properties(const ta_tinyscript_executor *state, ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    double ref = ta_unpack_scalar(object);
    if (kind == TA_WEAK_REF) {
        ta_object *weak = ta_object_at(state, ref, TA_OBJECT_WEAK_REF);
        return weak ? &weak->value.weak_ref.properties : NULL;
    }
    ta_ordered_table *table = ta_side_properties_type(kind) ? ta_table_at(state, ref, kind) : NULL;
    return table ? &table->properties : NULL;
}

static inline const ta_object *ta_iterator_object(const ta_tinyscript_executor *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_ITERATOR);
}

static inline const ta_record *ta_record_at(const ta_tinyscript_executor *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_RECORD);
    return slot ? slot->value.ordinary.record : NULL;
}

static inline bool ta_same_property(const ta_key *left, const ta_key *right)
{
    if (left->hash && right->hash && left->hash != right->hash) return false;
    return left->type == right->type && left->bits == right->bits &&
        left->tail.length == right->tail.length && (left->tail.data == right->tail.data || ta_equal(left->tail, right->tail));
}

static inline bool ta_record_put(ta_record *r, const ta_map_pair *pair, ta_arena *arena)
{
    return ta_record_store(r, pair, (ta_store_mode){arena, false});
}

static inline bool ta_record_define(ta_record *r, const ta_map_pair *pair, ta_arena *arena)
{
    return ta_record_store(r, pair, (ta_store_mode){arena, true});
}

static inline const ta_array *ta_array_at(const ta_tinyscript_executor *state, double ref)
{
    const ta_object *slot = ta_object_at(state, ref, TA_OBJECT_ARRAY);
    return slot ? slot->value.array : NULL;
}

/* A record or array to change, from the pointer ta_record_at or ta_array_at gave (the array with its
 * handle): a session's own payload itself. An intrinsic of the image's read-only heap is first
 * copied into the session's heap and its handle (the record's identity, the array's `ref`) rebound
 * to the copy, which may fail: NULL then means LIMIT, and the caller returns
 * ta_runtime_error(state, TA_TINYSCRIPT_LIMIT) before it has changed anything. Once it has the
 * writable pointer, the caller reads through it too. */
__attribute__((cold)) ta_record *ta_writable_image_record(ta_tinyscript_executor *state, const ta_record *record);
__attribute__((cold)) ta_array *ta_writable_image_array(ta_tinyscript_executor *state, const ta_array *array, uint32_t ref);

static inline ta_record *ta_writable_record(ta_tinyscript_executor *state, const ta_record *record)
{
    if (__builtin_expect(record && record->builtin_namespace, 0)) ta_note_builtins_patched(state);
    if (__builtin_expect(record && record->identity > TA_IMAGE_BASE, 0)) return ta_writable_image_record(state, record);
    return (ta_record *)(uintptr_t)record;
}

/* The writable record a write of key changes, as ta_writable_record, except that a write to the
 * global object or the script environment of a key that is no built-in binding (ta_binding_key)
 * keeps the realm's built-ins unpatched: Zod and Node.js shims add globals of their own at load. */
static inline ta_record *ta_writable_record_key(ta_tinyscript_executor *state, const ta_record *record, const ta_key *key)
{
    if (record->builtin_namespace) return ta_writable_namespace(state, record, key);
    return ta_writable_record(state, record);
}

static inline ta_array *ta_writable_array(ta_tinyscript_executor *state, const ta_array *array, double ref)
{
    if (__builtin_expect(array && ref > (double)TA_IMAGE_BASE, 0)) return ta_writable_image_array(state, array, (uint32_t)ref);
    return (ta_array *)(uintptr_t)array;
}

/* A record or array the current operation created itself (ta_new_record, ta_new_boxed_record,
 * ta_store_object), to fill in before control returns to the run loop. It is in the session's heap,
 * so it needs no copy and cannot fail; every other record or array a built-in changes goes through
 * ta_writable_record or ta_writable_array. */
static inline ta_record *ta_new_record_at(ta_tinyscript_executor *state, double ref)
{
    return ta_handle_slot(state, (uint32_t)ref)->value.ordinary.record;
}

static inline ta_array *ta_new_array_at(ta_tinyscript_executor *state, double ref)
{
    return ta_handle_slot(state, (uint32_t)ref)->value.array;
}

static inline ta_key ta_index_key(double index)
{
    if (index == 0) index = 0;
    else if (index != index) index = ta_binary64_nan();
    uint64_t bits = (ta_binary64){.number = index}.bits;
    return (ta_key){.type = TA_NUMBER, .value = index, .bits = bits, .hash = ta_key_hash_scalar(TA_NUMBER, bits)};
}

static inline ta_binary64 ta_record_ref(const ta_record *record)
{
    return record ? ta_pack_value(TA_RECORD, record->identity) : ta_pack_value(TA_NULL, 0);
}

static inline bool ta_callable(ta_binary64 v)
{
    uint8_t kind = ta_tag_kind(v.bits);
    return kind == TA_FUNCTION || kind == TA_NATIVE;
}

/* A Proxy's object (d-proxy-slice): a TA_PROXY value, or a callable proxy, a TA_FUNCTION whose
 * negative reference names a TA_OBJECT_PROXY as a bound function's names its record; else NULL. */
static inline const ta_object *ta_proxy_object(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (__builtin_expect(!ta_hot_view(state)->has_proxies, 1)) return NULL;
    uint8_t kind = ta_tag_kind(value.bits);
    if (kind == TA_PROXY) return ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_PROXY);
    if (kind != TA_FUNCTION || (int32_t)value.bits >= 0) return NULL;
    return ta_object_at(state, -ta_unpack_scalar(value), TA_OBJECT_PROXY);
}

/* What a lookup finds where it meets a Proxy on the chain before the key: an accessor no object holds,
 * so every fast path that leaves an accessor to the general path does so, and the general path
 * (property.c) gives the access to that proxy with the original receiver (10.1.8.1, 10.1.9.2,
 * 10.1.7.1). ta_chain_holder answers the proxy. */
static inline uint64_t ta_proxy_on_chain(void)
{
    return ta_pack_value(TA_ACCESSOR, 0).bits;
}

/* A lookup that starts at a parent, which ta_chain_lookup takes as its receiver: the mark when that
 * parent is a Proxy. */
static inline bool ta_proxy_parent(const ta_tinyscript_executor *state, ta_binary64 parent, uint64_t *value)
{
    /* A module namespace parent answers by its exports, as a Proxy by its traps (ta_chain_find). */
    if (!ta_proxy_object(state, parent) && ta_tag_kind(parent.bits) != TA_NAMESPACE) return false;
    *value = ta_proxy_on_chain();
    return true;
}

static inline bool ta_record_lookup(const ta_tinyscript_executor *state, ta_record_key query, uint64_t *value)
{
    const ta_record *record = query.record;
    return record && (ta_record_own(record, query.key, value) || ta_chain_lookup(state, (ta_key_query){record->prototype, query.key}, value) ||
        ta_proxy_parent(state, record->prototype, value));
}

/* Positive function references name image entries. Negative references name
 * fresh closure objects, including distinct evaluations of the same arrow. */
static inline ta_closure *ta_closure_at(const ta_tinyscript_executor *state, double ref)
{
    const ta_object *slot = ta_object_at(state, -ref, TA_OBJECT_CLOSURE);
    return slot ? slot->value.closure : NULL;
}


static inline const ta_bound_function *ta_bound_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_FUNCTION || (int32_t)value.bits >= 0) return NULL;
    const ta_object *o = ta_object_at(state, -ta_unpack_scalar(value), TA_OBJECT_BOUND_FUNCTION);
    return o ? o->value.bound : NULL;
}

/* A guest realm's own function object for a shared built-in (p4-realms): a bound function over the
 * native whose receiver is this mark plus the realm, a word no guest holds, and whose record is the
 * realm's record of the native. A call keeps its receiver and new.target and runs the native in that
 * realm (ta_call_native). */
static const uint32_t TA_REALM_NATIVE_MARK = 0x7fff0000u;

/* The realm a bound function is a built-in of, or 0 for an ordinary bound function. */
static inline uint32_t ta_realm_native(const ta_bound_function *bound)
{
    uint64_t base = ta_pack_value(TA_NATIVE, TA_REALM_NATIVE_MARK).bits;
    uint64_t word = bound->receiver.bits;
    return word > base && word - base <= UINT16_MAX ? (uint32_t)(word - base) : 0;
}

/* The running guest realm's function object for a native as that native, which a call runs in the
 * same realm, for the identity tests of intrinsics (an iterator method, the species getter, %Array%);
 * any other value as it is. */
static inline ta_binary64 ta_running_native(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_bound_function *bound = ta_bound_at(state, value);
    return bound && ta_realm_native(bound) && ta_realm_native(bound) == ta_running_realm(state) ? bound->target : value;
}

/* The native a guest realm's function object for a built-in stands for, of whichever realm; any
 * other value as it is. */
static inline ta_binary64 ta_realm_native_target(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_bound_function *bound = ta_tag_kind(value.bits) == TA_FUNCTION ? ta_bound_at(state, value) : NULL;
    return bound && ta_realm_native(bound) ? bound->target : value;
}

/* Whether a constructor is another guest realm's %Array%, which ArraySpeciesCreate takes as undefined
 * (ECMA-262 10.4.2.3 step 5.c): the program's Array seen from a guest realm, or a guest realm's
 * function object for Array seen from any other. */
static inline bool ta_other_realm_array(const ta_tinyscript_executor *state, ta_binary64 constructor)
{
    if (constructor.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) return ta_running_realm(state) != 0;
    const ta_bound_function *bound = ta_bound_at(state, constructor);
    return bound && ta_realm_native(bound) && ta_realm_native(bound) != ta_running_realm(state) &&
           bound->target.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits;
}

static inline ta_object *ta_cell_at(ta_tinyscript_executor *state, double ref)
{
    return ta_object_at(state, ref, TA_OBJECT_CELL);
}

/* The image's function table: whether a positive function reference names a guest function. */
static inline bool ta_guest_function_reference(const ta_tinyscript_executor *state, double reference)
{
    const ta_hot_state *hot = ta_hot_view(state);
    if (!(reference >= TA_NATIVE_ISPROTOTYPEOF + 1 && reference < hot->image_slot_count)) return false;
    return hot->image_slots[(uint32_t)reference] != 0;
}

/* Intrinsics. */

static inline const ta_record *ta_object_prototype(const ta_tinyscript_executor *state)
{
    return ta_hot_view(state)->root;
}

static inline uint32_t ta_well_known_id(const ta_tinyscript_executor *state, uint32_t id)
{
    return ta_hot_view(state)->well_known[id];
}

/* A session sets only the ids its module's image left 0; a session's record keeps those alone. */
static inline void ta_set_well_known(ta_tinyscript_executor *state, uint32_t id, uint32_t handle)
{
    ta_hot(state)->well_known[id] = handle;
}

/* The run loop's property caches. */

/* A filter over a set of keys (an image's read-only ones): two bits of 512 per key, the same for
 * equal keys. Its misses are sure; its hits are checked. */
enum { TA_KEY_FILTER_WORDS = 8 };
typedef struct { uint64_t words[TA_KEY_FILTER_WORDS]; } ta_key_filter;

static inline uint64_t ta_key_mix(const ta_key *key)
{
    uint64_t mix = key->bits ^ ((uint64_t)key->type << 56) ^ ((uint64_t)key->tail.length << 40);
    if (key->tail.length >= 2) /* UTF-16LE: the low bytes of the first, middle and last units. */
        mix ^= key->tail.data[0] ^ (uint64_t)key->tail.data[(key->tail.length / 2) & ~(size_t)1] << 8 ^
            (uint64_t)key->tail.data[key->tail.length - 2] << 16;
    return mix * 0x9E3779B97F4A7C15u;
}

static inline void ta_key_filter_add(ta_key_filter *filter, const ta_key *key)
{
    uint64_t mix = ta_key_mix(key);
    filter->words[mix >> 61] |= (uint64_t)1 << (mix >> 55 & 63);
    filter->words[mix >> 52 & 7] |= (uint64_t)1 << (mix >> 46 & 63);
}

static inline bool ta_key_filter_may_hold(const ta_key_filter *filter, const ta_key *key)
{
    uint64_t mix = ta_key_mix(key);
    return (filter->words[mix >> 61] >> (mix >> 55 & 63) & 1) && (filter->words[mix >> 52 & 7] >> (mix >> 46 & 63) & 1);
}

/* Whether the session made a read-only array index. The image's read-only fields are on its
 * records (the global object, Math, the constructors and their prototypes), which
 * ta_readonly_property checks through the module's filter, and none is an array index, so an index
 * write needs only the session's. */
static inline bool ta_has_read_only_index(const ta_tinyscript_executor *state)
{
    return ta_hot_view(state)->has_read_only_index;
}

static inline void ta_note_read_only_field(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    hot->has_read_only_fields = true;
    hot->has_read_only_index = true;
    hot->read_only_mask = UINT32_MAX;
}

static inline void ta_note_read_only_key(ta_tinyscript_executor *state, const ta_key *key)
{
    ta_hot_state *hot = ta_hot(state);
    hot->has_read_only_fields = true;
    hot->read_only_mask |= UINT32_C(1) << (ta_key_hash(key) & 31u);
    if (key->type == TA_NUMBER) hot->has_read_only_index = true;
}

static inline bool ta_has_guest_accessors(const ta_tinyscript_executor *state)
{
    return ta_hot_view(state)->has_guest_accessors;
}

static inline void ta_note_guest_accessor(ta_tinyscript_executor *state)
{
    ta_hot(state)->has_guest_accessors = true;
}

/* Whether a guest accessor may be on a chain past its receiver (has_prototype_accessors). */
static inline bool ta_has_prototype_accessors(const ta_tinyscript_executor *state)
{
    return ta_hot_view(state)->has_prototype_accessors;
}

static inline void ta_note_prototype_accessor(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    hot->has_guest_accessors = hot->has_prototype_accessors = true;
}

/* Whether a built-in prototype with native setters is built: URL.prototype, which exists once URL is
 * (the url family, built only for a program that names URL or URLSearchParams),
 * AbortSignal.prototype (onabort), once AbortSignal is, or Event.prototype (cancelBubble,
 * returnValue), once Event is. A write then looks for a setter on the chain,
 * as it does once guest code defines an accessor, but no other path leaves its fast arm:
 * has_guest_accessors means guest code can run on a property access only. */
static inline bool ta_has_native_setters(const ta_tinyscript_executor *state)
{
    const uint32_t *well_known = ta_hot_view(state)->well_known;
    return well_known[TA_WELL_KNOWN_CONSTRUCTOR + ta_constructor_slots[TA_NATIVE_GLOBAL_URL]] != 0 ||
        well_known[TA_WELL_KNOWN_CONSTRUCTOR + ta_constructor_slots[TA_NATIVE_GLOBAL_ABORTSIGNAL]] != 0 ||
        well_known[TA_WELL_KNOWN_CONSTRUCTOR + ta_constructor_slots[TA_NATIVE_GLOBAL_EVENT]] != 0;
}

/* The caches of an object's named reads (fields, has_fields) keep each object's entries in one set
 * of TA_FIELD_CACHE_WAYS, chosen by the object; the name chooses the entry in it. A write to the
 * object clears its set only (ta_invalidate_record_fields). */
static inline uint32_t ta_object_cache_set(uint32_t object, uint32_t size)
{
    return (((object * UINT32_C(2654435761)) >> 8) & (size / TA_FIELD_CACHE_WAYS - 1u)) * TA_FIELD_CACHE_WAYS;
}

static inline uint32_t ta_field_cache_index(uint32_t object, int32_t name)
{
    return ta_object_cache_set(object, TA_FIELD_CACHE_SIZE) + (((uint32_t)name * UINT32_C(2246822519)) >> (32 - TA_FIELD_CACHE_WAY_BITS));
}

static inline uint32_t ta_layout_cache_index(uint32_t identity, int32_t name)
{
    uint32_t mixed = (identity * UINT32_C(2654435761)) ^ ((uint32_t)name * UINT32_C(2246822519));
    return (mixed ^ (mixed >> 16)) & (TA_LAYOUT_CACHE_SIZE - 1u);
}

static inline uint32_t ta_array_cache_index(int32_t name)
{
    return ((uint32_t)name * UINT32_C(2654435761)) >> 26;
}

static inline uint32_t ta_collection_cache_index(int32_t name, uint8_t kind)
{
    return (((uint32_t)name ^ kind) * UINT32_C(2654435761)) >> 28;
}

static inline uint32_t ta_has_cache_index(uint32_t object, int32_t name)
{
    return ta_object_cache_set(object, TA_HAS_CACHE_SIZE) + (((uint32_t)name * UINT32_C(2246822519)) >> (32 - TA_FIELD_CACHE_WAY_BITS));
}

/* An object of the image heap, which no session makes: not a linked instance's either. */
static inline bool ta_image_handle(uint32_t id)
{
    return id > TA_IMAGE_BASE && id < TA_LINKED_BASE;
}

/* Whether a value names the same thing in every session of a program: a primitive, a built-in, a
 * static string, a well-known symbol, a function of the program's table or an image object. */
static inline bool ta_shared_value(uint64_t bits)
{
    uint32_t raw = (uint32_t)bits;
    switch (ta_tag_kind(bits)) {
        case TA_NUMBER: case TA_BOOLEAN: case TA_NULL: case TA_VOID: case TA_NATIVE: return true;
        case TA_STRING: return (int32_t)raw >= 0;
        case TA_SYMBOL: return (int32_t)raw < 0;
        case TA_FUNCTION: return (int32_t)raw >= 0 || ta_image_handle(0u - raw); /* A slot, or a closure's handle. */
        case TA_RECORD: case TA_ARRAY: return ta_image_handle(raw);
        default: return false;
    }
}

/* The epoch an answer about the chain from parent (an object's handle) carries: the program's when
 * the chain is the image's, every object on it an image object, so that the answer survives swaps
 * between the program's sessions; else the session's. */
static inline uint32_t ta_chain_epoch(const ta_hot_state *hot, uint32_t parent)
{
    return ta_image_handle(parent) ? hot->shared_epoch : hot->field_epoch;
}

/* The epoch a value read from the chain from parent carries: the chain's, when the value is
 * every session's too. */
static inline uint32_t ta_answer_epoch(const ta_hot_state *hot, uint32_t parent, uint64_t value)
{
    return ta_shared_value(value) ? ta_chain_epoch(hot, parent) : hot->field_epoch;
}

/* Empties every cache whose entries carry an epoch: when an epoch counter wraps. */
static inline void ta_zero_epoch_caches(ta_hot_state *hot)
{
    ta_zero(hot->array_fields, sizeof hot->array_fields);
    ta_zero(hot->string_fields, sizeof hot->string_fields);
    ta_zero(hot->has_fields, sizeof hot->has_fields);
    ta_zero(hot->typed_lengths, sizeof hot->typed_lengths);
    ta_zero(hot->inherited, sizeof hot->inherited);
    ta_zero(hot->plain_adds, sizeof hot->plain_adds);
    ta_zero(hot->collection_fields, sizeof hot->collection_fields);
    ta_zero(hot->function_prototypes, sizeof hot->function_prototypes);
    ta_zero(hot->site_reads, sizeof hot->site_reads);
    ta_zero(hot->call_sites, sizeof hot->call_sites);
    hot->keyless.prototype = 0;
    hot->descriptor_root.root = 0;
    hot->regexp_exec_epoch = hot->regexp_match_epoch = 0;
    hot->collection_plain[0] = hot->collection_plain[1] = 0;
    hot->plain_chain.parent = 0;
    hot->array_methods.parent = 0;
    ta_zero(&hot->array_iterator, sizeof hot->array_iterator);
    ta_zero(&hot->array_iterator_chain, sizeof hot->array_iterator_chain);
    ta_zero(&hot->array_pristine, sizeof hot->array_pristine);
}

static inline void ta_invalidate_fields(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    _Static_assert(TA_FIELD_CACHE_SIZE / TA_FIELD_CACHE_WAYS <= 64, "one bit of cached_sets per set of fields");
    /* ta_note_cached_record sets a bit of cached_records only with one of cached_sets: with no set,
     * cached_records is clear already. */
    if (hot->cached_sets) {
        for (uint64_t sets = hot->cached_sets; sets != 0; sets &= sets - 1u) {
            ta_field_read *set = hot->fields + (uint32_t)__builtin_ctzll(sets) * TA_FIELD_CACHE_WAYS;
            for (unsigned i = 0; i < TA_FIELD_CACHE_WAYS; ++i) set[i].object = 0;
        }
        hot->cached_sets = 0;
        ta_zero(hot->cached_records, sizeof hot->cached_records);
    }
    if (++hot->field_epoch == ta_program_epoch_first) {
        ta_zero_epoch_caches(hot);
        hot->field_epoch = 1;
    }
    ta_refresh_shared_epoch(state);
}

/* Another program's sessions run from here: no answer of the last program's holds. */
static inline void ta_new_program_epoch(ta_tinyscript_executor *state)
{
    ta_hot_state *hot = ta_hot(state);
    if (hot->program_epoch < ta_program_epoch_first || ++hot->program_epoch == 0) {
        ta_zero_epoch_caches(hot);
        hot->program_epoch = ta_program_epoch_first;
    }
    ta_refresh_shared_epoch(state);
}

/* Notes that fields or has_fields now holds an entry of the record id. */
static inline void ta_note_cached_record(ta_hot_state *hot, uint32_t id)
{
    hot->cached_sets |= UINT64_C(1) << (ta_object_cache_set(id, TA_FIELD_CACHE_SIZE) / TA_FIELD_CACHE_WAYS);
    hot->cached_records[(id >> 6) & (TA_CACHED_RECORD_WORDS - 1u)] |= UINT64_C(1) << (id & 63u);
}

static inline void ta_invalidate_record_fields(ta_tinyscript_executor *state, const ta_record *record)
{
    if (!record || record->is_prototype) { ta_invalidate_fields(state); return; }
    ta_hot_state *hot = ta_hot(state);
    uint32_t id = record->identity;
    if (!(hot->cached_records[(id >> 6) & (TA_CACHED_RECORD_WORDS - 1u)] >> (id & 63u) & 1u)) return;
    ta_field_read *fields = hot->fields + ta_object_cache_set(id, TA_FIELD_CACHE_SIZE);
    for (unsigned i = 0; i < TA_FIELD_CACHE_WAYS; ++i)
        if (fields[i].object == id) fields[i].object = 0;
    uint32_t has = ta_object_cache_set(id, TA_HAS_CACHE_SIZE);
    for (unsigned i = has; i < has + TA_FIELD_CACHE_WAYS; ++i)
        if (hot->has_fields[i].object == id) hot->has_fields[i].object = 0;
}

/* The prototype an array whose prototype is implicit (0) has: the program realm's Array.prototype,
 * whichever realm runs (an array a guest realm makes names its own, ta_realm_array_prototype). */
static inline uint32_t ta_implicit_array_prototype(const ta_tinyscript_executor *state)
{
    const ta_hot_state *hot = ta_hot_view(state);
    return __builtin_expect(hot->program_array_prototype == 0, 1) ? hot->well_known[TA_WELL_KNOWN_ARRAY_PROTOTYPE] : hot->program_array_prototype;
}

/* An array's prototype as ta_parent_ref answers it. */
static inline uint64_t ta_array_parent(const ta_tinyscript_executor *state, const ta_array *array)
{
    return array->prototype.bits ? array->prototype.bits : ta_pack_value(TA_ARRAY, ta_implicit_array_prototype(state)).bits;
}

/* Whether receiver is an array with no accessor of its own whose chain is plain_chain's: the element
 * methods meet no getter or Proxy there, and run in the native. */
static inline bool ta_elements_plain(const ta_tinyscript_executor *state, ta_binary64 receiver)
{
    if (ta_tag_kind(receiver.bits) != TA_ARRAY) return false;
    const ta_hot_state *hot = ta_hot_view(state);
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
    return array && !array->has_own_accessors && ta_cache_epoch_valid(hot, hot->plain_chain.epoch) &&
        hot->plain_chain.parent == ta_array_parent(state, array);
}

/* array-guest.c: ta_elements_plain, with the chain walked and remembered when the cache does not
 * answer; false with an error pending only when the walk failed. */
bool ta_array_chain_plain(ta_tinyscript_executor *state, ta_binary64 receiver, bool *plain);
/* interpreter.c: String.prototype's methods from charCodeAt to toWellFormed on a string whose
 * arguments convert without guest code, and a collection's get, has, set, add or delete on the
 * collection itself, answered without the native call's window; false when the general call must. */
bool ta_bc_text_method(ta_tinyscript_executor *state, const ta_method_call *call, ta_binary64 *out);
bool ta_bc_collection_call(ta_tinyscript_executor *state, const ta_method_call *call, ta_binary64 *out);
/* interpreter.c: the for-in steps' intrinsics (OBJECT_PROTOTYPE, OBJECT_HAS_OWN, OWN_ENUMERABLE,
 * OBJECT_KEYS, OBJECT_NAMES) on a plain record of the session, answered as the general intrinsic
 * answers them; false when it must answer. */
bool ta_bc_own_answer(ta_tinyscript_executor *invocation, uint32_t intrinsic, ta_bc_binary_op *op);
/* interpreter.c: value appended to a dense array whose values are full, its values moved to a block
 * twice as large; false, with the array as it was, when the heap has no room. */
bool ta_bc_array_push_grow(ta_tinyscript_executor *invocation, ta_array *array, uint64_t value);
/* native.c: a called native's answer that runs no guest code, given before its window
 * (ta_call_window); false, nothing observable changed, when the window must answer. */
bool ta_native_quick(ta_tinyscript_executor *state, const ta_native_invocation *call, ta_binary64 *out);

/* Notes that parent is, or is about to be, some object's prototype. Every path that gives an object
 * a prototype calls it: a record or an array of the session keeps the mark for as long as it lives
 * (an image's object is marked when its copy is made), and a write to it invalidates more. */
static inline void ta_mark_prototype(ta_tinyscript_executor *state, ta_binary64 parent)
{
    uint8_t kind = ta_tag_kind(parent.bits);
    if (kind != TA_RECORD && kind != TA_ARRAY) {
        /* A lookup past a proxy finds an accessor (ta_proxy_on_chain): the fast paths that assume
         * none on a chain stop assuming it. */
        if (ta_proxy_object(state, parent) || kind == TA_NAMESPACE) {
            ta_note_prototype_accessor(state);
            ta_hot(state)->has_prototype_proxies = true;
        }
        return;
    }
    ta_hot_state *hot = ta_hot(state);
    uint32_t ref = (uint32_t)parent.bits;
    bool session = ref - 1u < hot->object_count;
    if (!session && ta_image_handle(ref)) {
        uint32_t copy = ta_image_copy(state, ref);
        if (copy) {
            ref = copy;
            session = true;
        }
    }
    if (session) {
        ta_object *slot = hot->objects - ref;
        bool accessors = false;
        if (kind == TA_RECORD && slot->kind == TA_OBJECT_RECORD) {
            slot->value.ordinary.record->is_prototype = true;
            accessors = slot->value.ordinary.record->has_own_accessors;
        } else if (kind == TA_ARRAY && slot->kind == TA_OBJECT_ARRAY) {
            slot->value.array->is_prototype = true;
            accessors = slot->value.array->has_own_accessors;
        }
        /* Its own accessors are on the chains of the objects it is the prototype of now. */
        if (accessors && hot->has_guest_accessors) hot->has_prototype_accessors = true;
    }
}

/* function_prototypes' entry for a key: a generator's value, or ta_construct_key's. */
static inline ta_function_prototype_read *ta_function_prototype_entry(ta_hot_state *hot, uint64_t key)
{
    return &hot->function_prototypes[((uint32_t)key * UINT32_C(2654435761)) >> 27];
}

/* The key under which function_prototypes holds what new of a constructor makes: its value with a
 * kind no value has, so a generator's entry never answers new of the generator. */
enum { TA_CONSTRUCT_KEY_KIND = 0xf0 };
static inline uint64_t ta_construct_key(ta_binary64 constructor)
{
    return ta_tag_prefix(TA_CONSTRUCT_KEY_KIND) | (uint32_t)constructor.bits;
}

/* Keys and strings. */

static inline void ta_write_ascii_units(ta_writer *out, ta_bytes text)
{
    ta_buffer *buffer = out->output;
    if (text.length > (buffer->capacity - buffer->length) / 2) { out->failed = true; return; }
    for (size_t i = 0; i < text.length; ++i) {
        buffer->data[buffer->length++] = text.data[i];
        buffer->data[buffer->length++] = 0;
    }
}

/* native.c: the property key of a native's name. Only native.c reads ta_native_methods itself
 * (ta_native_method_at for the others), so the other object files hold no copy of it. */
ta_key ta_native_key(unsigned id);
/* native.c: fills hot.native_entries. */
void ta_load_native_routes(ta_tinyscript_executor *state);

static inline ta_key ta_fixed_key(int32_t reference)
{
    unsigned i = (unsigned)(reference - TA_FIELD_LENGTH);
    return (ta_key){.type = TA_STRING, .value = reference,
        .tail = {ta_field_names[i].units, ta_field_names[i].length}, .hash = ta_field_names[i].hash};
}

/* An array's own data property: an element, or its length. */
static inline __attribute__((always_inline)) bool ta_array_own(const ta_array *array, const ta_key *key, uint64_t *value)
{
    if (ta_array_get(array, key, value)) return true;
    ta_key length = ta_fixed_key(TA_FIELD_LENGTH);
    if (key->type == TA_STRING && ta_same_property(key, &length)) {
        *value = ta_pack_value(TA_NUMBER, array->length).bits;
        return true;
    }
    return false;
}

/* Literal string references name immutable UTF-16 records in the image.
 * Cache their canonical property keys once across all objects in a call. */
static inline bool ta_property_key(ta_tinyscript_executor *state, ta_binary64 value, ta_key *key)
{
    int32_t ref = (int32_t)(uint32_t)value.bits;
    if (ta_tag_kind(value.bits) != TA_STRING || ref < 0) return ta_compute_property_key(state, value, key);
#ifdef TA_DEBUG_CACHE_ORACLE
    return ta_compute_property_key(state, value, key);
#else
    ta_hot_state *hot = ta_hot(state);
    unsigned slot = ((uint32_t)ref >> 1) % TA_IMAGE_KEY_CACHE;
    if (hot->image_keys[slot].name == ref) {
        *key = hot->image_keys[slot].key;
        return true;
    }
    if (!ta_compute_property_key(state, value, key)) return false;
    hot->image_keys[slot].name = ref;
    hot->image_keys[slot].key = *key;
    return true;
#endif
}

static inline bool ta_get_plan(ta_tinyscript_executor *state, ta_binary64 receiver, ta_accessor_call *call)
{
    ta_binary64 *value = ta_peek(state, 0);
    if (ta_tag_kind(value->bits) != TA_ACCESSOR) return true;
    ta_accessor_descriptor pair;
    if (!ta_accessor_pair(state, value->bits, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    *value = ta_pack_value(TA_VOID, 0);
    if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAY_SPECIES).bits) {
        *value = receiver;
        return true;
    }
    if (!ta_callable(pair.get)) return true;
    if (!call) return ta_runtime_error(state, TA_TINYSCRIPT_UNSUPPORTED);
    *call = (ta_accessor_call){.receiver = receiver, .target = pair.get};
    return true;
}

/* A property's key and value, as a built-in defines it. */
typedef struct { ta_key key; ta_binary64 value; } ta_property_entry;

static inline bool ta_hidden_field(ta_tinyscript_executor *state, ta_record *record, ta_property_entry field)
{
    field.key.hidden = true;
    if (field.key.read_only) ta_note_read_only_key(state, &field.key);
    ta_map_pair pair = {.key = field.key, .value = field.value.bits};
    return ta_record_put(record, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

static inline uint32_t ta_integer_bits(double value)
{
    return (uint32_t)(int32_t)value;
}

/* ToUint32 truncates before reducing modulo 2^32. Extract the low bits
 * directly so non-finite and out-of-range Numbers never reach a C cast. */
static inline uint32_t ta_number_word(double number)
{
    uint64_t bits = (ta_binary64){.number = number}.bits;
    int exponent = (int)((bits >> 52) & 2047) - 1023;
    if (exponent < 0 || exponent >= 84) return 0;
    uint64_t mantissa = (bits & UINT64_C(0xfffffffffffff)) | (UINT64_C(1) << 52);
    uint32_t word = exponent < 52 ? (uint32_t)(mantissa >> (52 - exponent)) : (uint32_t)mantissa << (exponent - 52);
    return bits >> 63 ? 0u - word : word;
}

#endif
