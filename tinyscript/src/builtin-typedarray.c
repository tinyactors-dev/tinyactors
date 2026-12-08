/* Built-in typed arrays over %TypedArray% (ECMA-262 23.2): Int8Array, Uint8Array, Uint8ClampedArray,
 * Int16Array, Uint16Array, Int32Array, Uint32Array, Float16Array, Float32Array, Float64Array,
 * BigInt64Array and BigUint64Array, their
 * constructors, %TypedArray%.prototype's methods and getters, and %TypedArray%.from and of; and
 * ArrayBuffer (25.1). A typed array's elements are a stretch of a byte store, little-endian, which
 * subarray's views and an ArrayBuffer share; its ArrayBuffer is made at its first read, so a view
 * that never reads it pays nothing. */
#include "builtin.h"

/* The most bytes a store holds: past it, the allocation AllocateArrayBuffer makes fails (25.1.3.1). */
static const double ta_most_bytes = 1073741824.0;

/* Each element type's constructor and name ([[TypedArrayName]]). */
static const uint16_t ta_element_constructors[TA_ELEMENT_COUNT] = {
    [TA_ELEMENT_UINT8] = TA_NATIVE_GLOBAL_UINT8ARRAY, [TA_ELEMENT_INT8] = TA_NATIVE_GLOBAL_INT8ARRAY,
    [TA_ELEMENT_UINT8CLAMPED] = TA_NATIVE_GLOBAL_UINT8CLAMPEDARRAY, [TA_ELEMENT_INT16] = TA_NATIVE_GLOBAL_INT16ARRAY,
    [TA_ELEMENT_UINT16] = TA_NATIVE_GLOBAL_UINT16ARRAY, [TA_ELEMENT_INT32] = TA_NATIVE_GLOBAL_INT32ARRAY,
    [TA_ELEMENT_UINT32] = TA_NATIVE_GLOBAL_UINT32ARRAY, [TA_ELEMENT_FLOAT32] = TA_NATIVE_GLOBAL_FLOAT32ARRAY,
    [TA_ELEMENT_FLOAT64] = TA_NATIVE_GLOBAL_FLOAT64ARRAY, [TA_ELEMENT_FLOAT16] = TA_NATIVE_GLOBAL_FLOAT16ARRAY,
    [TA_ELEMENT_BIGINT64] = TA_NATIVE_GLOBAL_BIGINT64ARRAY, [TA_ELEMENT_BIGUINT64] = TA_NATIVE_GLOBAL_BIGUINT64ARRAY,
};
static const char *const ta_element_names[TA_ELEMENT_COUNT] = {
    "Uint8Array", "Int8Array", "Uint8ClampedArray", "Int16Array", "Uint16Array", "Int32Array", "Uint32Array",
    "Float32Array", "Float64Array", "Float16Array", "BigInt64Array", "BigUint64Array",
};

uint32_t ta_typedarray_constructor(unsigned type)
{
    return type < TA_ELEMENT_COUNT ? ta_element_constructors[type] : 0;
}

int ta_typedarray_type(uint32_t native)
{
    for (int type = 0; type < TA_ELEMENT_COUNT; ++type)
        if (ta_element_constructors[type] == native) return type;
    return -1;
}

const char *ta_typedarray_name(const ta_record *record)
{
    return ta_element_names[((const ta_byte_box *)record)->type];
}

/* The typed array a value is, or NULL. */
ta_byte_box *ta_byte_array_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_UINT8ARRAY ? (ta_byte_box *)object->value.ordinary.record : NULL;
}

/* The TypeError of a detached ArrayBuffer's bytes, read or written (IsDetachedBuffer, 25.1.3.4). */
bool ta_detached_error(ta_tinyscript_executor *state)
{
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform this operation on a detached ArrayBuffer");
}

bool ta_immutable_error(ta_tinyscript_executor *state)
{
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot write to, resize or detach an immutable ArrayBuffer");
}

/* IsTypedArrayOutOfBounds (10.4.5.12): its ArrayBuffer was detached, or a resize left it outside. */
static bool ta_out_of_bounds(const ta_byte_box *box)
{
    return box->detached || box->out_of_bounds;
}

/* The TypeError of a typed array out of bounds: detached, or outside its resized ArrayBuffer. */
static bool ta_bounds_error(ta_tinyscript_executor *state, const ta_byte_box *box)
{
    if (box->detached) return ta_detached_error(state);
    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform this operation on an out-of-bounds typed array");
}

bool ta_detached_view(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_byte_box *box = ta_byte_array_at(state, value);
    return box && ta_out_of_bounds(box);
}

/* ValidateTypedArray (23.2.4.4): the receiver as a typed array, or a TypeError, also when it is
 * out of bounds (IsTypedArrayOutOfBounds). */
static ta_byte_box *ta_valid_bytes(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    ta_byte_box *box = ta_byte_array_at(state, receiver);
    if (!box) ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
    else if (ta_out_of_bounds(box)) {
        ta_bounds_error(state, box);
        return NULL;
    }
    return box;
}

/* A typed array's element count. */
static size_t ta_count(const ta_byte_box *box)
{
    return box->bytes.length / ta_element_size(box->type);
}

/* The elements it holds now: none when out of bounds (TypedArrayLength of a witness record). */
static size_t ta_present(const ta_byte_box *box)
{
    return ta_out_of_bounds(box) ? 0 : ta_count(box);
}

/* The address of a typed array's element. */
static uint8_t *ta_element_at(const ta_byte_box *box, size_t index)
{
    return (uint8_t *)(uintptr_t)box->bytes.data + index * ta_element_size(box->type);
}

/* ToNumber, a guest conversion refused by the conversion itself; a TypeError for a BigInt (7.1.4). */
bool ta_number_of(ta_tinyscript_executor *state, ta_binary64 value, double *number)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER) {
        *number = value.number;
        return true;
    }
    if (!ta_to_numeric(state, &value)) return false;
    if (ta_tag_kind(value.bits) == TA_BIGINT) return ta_numeric_type_error(state, value, "Cannot convert a BigInt to a Number");
    *number = value.number;
    return true;
}

/* ToIntegerOrInfinity (7.1.5). */
bool ta_integer_of(ta_tinyscript_executor *state, ta_binary64 value, double *integer)
{
    double number;
    if (!ta_number_of(state, value, &number)) return false;
    *integer = number != number ? 0 : ta_round_integral(TA_OP_F64_TRUNC, number) + 0.0;
    return true;
}

/* Whether an element type holds BigInts (IsBigIntElementType, 23.2.7). */
static bool ta_bigint_type(uint8_t type)
{
    return type >= TA_ELEMENT_BIGINT64;
}

/* BigInt of 64 bits (NumericToRawBytes and RawBytesToNumeric of BigInt64 and BigUint64, 25.1.3.13,
 * 25.1.3.16): ToBigInt64 and ToBigUint64 (7.1.15, 7.1.16) keep a BigInt's low 64 bits in two's
 * complement; a read makes a BigInt of them, signed or not. */
static bool ta_bigint_bits_of(ta_tinyscript_executor *state, ta_binary64 value, uint64_t *bits)
{
    if (!ta_to_bigint(state, value)) return false;
    const ta_bigint *integer = ta_bigint_at(state, ta_pop(state));
    if (!integer) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint64_t magnitude = (integer->count ? integer->limbs[0] : 0) | (integer->count > 1 ? (uint64_t)integer->limbs[1] << 32 : 0);
    *bits = integer->negative ? 0 - magnitude : magnitude;
    return true;
}

bool ta_push_bigint_bits(ta_tinyscript_executor *state, uint64_t bits, uint8_t type)
{
    bool negative = type == TA_ELEMENT_BIGINT64 && bits >> 63;
    uint64_t magnitude = negative ? 0 - bits : bits;
    uint8_t bytes[8];
    for (size_t index = 0; index < 8; ++index) bytes[7 - index] = (uint8_t)(magnitude >> (8 * index));
    ta_bigint *integer = ta_bigint_decode(ta_heap_arena(state), (ta_bytes){bytes, 8}, TA_BIGINT_MAGNITUDE);
    if (integer && integer->count) integer->negative = negative;
    if (!ta_managed_store(state, integer)) return false;
    return ta_push_slot(state, ta_pack_value(TA_BIGINT, ta_pop(state)));
}

/* A value converted by ToNumber, or ToBigInt for a BigInt type, and stored as an element. */
typedef struct { uint8_t *at; uint8_t type; } ta_element_slot;

static bool ta_store_value(ta_tinyscript_executor *state, ta_binary64 value, ta_element_slot slot)
{
    if (ta_bigint_type(slot.type)) {
        uint64_t bits;
        if (!ta_bigint_bits_of(state, value, &bits)) return false;
        ta_store_bits(slot.at, bits, 8);
        return true;
    }
    double number;
    if (!ta_number_of(state, value, &number)) return false;
    ta_element_store(slot.at, slot.type, number);
    return true;
}

bool ta_push_element(ta_tinyscript_executor *state, const ta_byte_box *box, size_t index)
{
    const uint8_t *at = box->bytes.data + index * ta_element_size(box->type);
    if (ta_bigint_type(box->type)) return ta_push_bigint_bits(state, ta_element_bits(at, 8), box->type);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_element_number(at, box->type)));
}

/* A relative index clamped to [0, length], as slice, fill and copyWithin take theirs. */
static size_t ta_clamped(double relative, size_t length)
{
    if (relative < 0) {
        relative += (double)length;
        return relative < 0 ? 0 : (size_t)relative;
    }
    return relative > (double)length ? length : (size_t)relative;
}

/* A relative index into length elements; index holds the fallback, used when the argument is undefined. */
typedef struct { size_t length; size_t *index; } ta_relative_index;

static bool ta_relative_argument(ta_tinyscript_executor *state, ta_binary64 value, ta_relative_index relative_index)
{
    double relative;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_integer_of(state, value, &relative)) return false;
    *relative_index.index = ta_clamped(relative, relative_index.length);
    return true;
}

/* A new store of zero bytes; its handle in *store. */
static bool ta_new_store(ta_tinyscript_executor *state, size_t length, uint32_t *store)
{
    ta_arena *arena = ta_heap_arena(state);
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    uint8_t *data = storage ? ta_allocate(arena, length, 1) : NULL;
    if (!data) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    ta_zero(data, length);
    *storage = (ta_buffer){data, length, length};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, (uint32_t)length, 0}})) return false;
    *store = (uint32_t)-ta_pop(state); /* A store is a string object: its handle is pushed negated. */
    return true;
}

uint8_t *ta_store_data(const ta_tinyscript_executor *state, uint32_t store)
{
    if (!store) return NULL;
    const ta_object *object = ta_handle_slot(state, store);
    return object->kind == TA_OBJECT_SHARED ? object->value.shared->data : object->value.string.storage->data;
}

ta_tinyscript_shared_block *ta_shared_store(const ta_tinyscript_executor *state, uint32_t store)
{
    const ta_object *object = store ? ta_handle_slot(state, store) : NULL;
    return object && object->kind == TA_OBJECT_SHARED ? object->value.shared : NULL;
}

bool ta_typed_fixed_length(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_byte_box *box = ta_byte_array_at(state, value);
    if (!box || box->tracking) return !box;
    const ta_object *object = box->buffer ? ta_object_at(state, box->buffer, TA_OBJECT_RECORD) : NULL;
    const ta_buffer_box *buffer = object && object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER ?
        (const ta_buffer_box *)object->value.ordinary.record : NULL;
    return !buffer || !buffer->resizable || buffer->shared;
}

/* The ArrayBuffer or SharedArrayBuffer a value is, or NULL. A SharedArrayBuffer's length is read
 * from its block again, which another session may have grown. */
ta_buffer_box *ta_buffer_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_ARRAYBUFFER) return NULL;
    ta_buffer_box *buffer = (ta_buffer_box *)object->value.ordinary.record;
    if (__builtin_expect(buffer->shared, 0)) buffer->length = (uint32_t)ta_shared_length(ta_shared_store(state, buffer->store));
    return buffer;
}

/* What a new typed array views: its element type and byte length, a stretch of a store or, for no
 * store, new zero bytes; and the ArrayBuffer of the store when there is one already (0 for none). */
typedef struct { size_t length; uint32_t store, offset, buffer; uint8_t type; bool tracking; } ta_byte_view;

/* A new typed array of the view, with the prototype (its type's prototype when it is not an object),
 * pushed; its record, or NULL when it failed. */
static ta_byte_box *ta_new_bytes(ta_tinyscript_executor *state, ta_byte_view view, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, ta_element_constructors[view.type]), &prototype)) return NULL;
    if (!view.store && view.length && !ta_new_store(state, view.length, &view.store)) return NULL;
    ta_byte_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_byte_box));
    if (!box) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    *box = (ta_byte_box){.ordinary = {.prototype = prototype, .indices = ta_bigint_type(view.type) ? TA_INDICES_BIGINT : TA_INDICES_BYTES}, .store = view.store, .offset = view.offset,
        .buffer = view.buffer, .declared = (uint32_t)view.length, .type = view.type, .tracking = view.tracking};
    if (view.buffer) box->immutable = ta_buffer_at(state, ta_pack_value(TA_RECORD, view.buffer))->immutable;
    /* An immutable view's elements are read-only, for a write that reaches them through the chain. */
    if (box->immutable) ta_note_read_only_field(state);
    if (view.length) {
        box->bytes = (ta_bytes){ta_store_data(state, view.store) + view.offset, view.length};
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_UINT8ARRAY}})) return NULL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) ? box : NULL;
}

/* A new ArrayBuffer over the store (0 for none) of length bytes, with the prototype
 * (ArrayBuffer.prototype when it is not an object), pushed; its handle, or 0 when it failed. */
typedef struct { uint32_t store, length; ta_binary64 prototype; } ta_buffer_shape;

static uint32_t ta_new_buffer(ta_tinyscript_executor *state, ta_buffer_shape shape)
{
    if (!ta_object_type(ta_tag_kind(shape.prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAYBUFFER), &shape.prototype)) return 0;
    ta_buffer_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_buffer_box));
    if (!box) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return 0;
    }
    *box = (ta_buffer_box){.ordinary = {.prototype = shape.prototype, .indices = TA_INDICES_NONE}, .store = shape.store, .length = shape.length};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_ARRAYBUFFER}})) return 0;
    double handle = ta_pop(state);
    return ta_push_slot(state, ta_pack_value(TA_RECORD, handle)) ? (uint32_t)handle : 0;
}

/* Makes the ArrayBuffer of a typed array's store when the view has none yet: it views the whole
 * store. Nothing is left pushed. */
bool ta_view_buffer(ta_tinyscript_executor *state, ta_binary64 view)
{
    ta_byte_box *box = ta_byte_array_at(state, view);
    if (box->buffer) return true;
    uint32_t length = 0;
    if (box->store) length = (uint32_t)((const ta_object *)ta_handle_slot(state, box->store))->value.string.storage->length;
    uint32_t buffer = ta_new_buffer(state, (ta_buffer_shape){box->store, length, ta_pack_value(TA_VOID, 0)});
    if (!buffer) return false;
    (void)ta_pop_slot(state);
    ta_byte_array_at(state, view)->buffer = buffer;
    return true;
}


/* A new typed array of the type with length zero elements and the prototype, pushed; its record, or
 * NULL when it failed (a RangeError for a length out of range). */
typedef struct { double length; uint8_t type; ta_binary64 prototype; } ta_array_shape;

static ta_byte_box *ta_new_typed(ta_tinyscript_executor *state, ta_array_shape shape)
{
    if (!(shape.length >= 0 && shape.length <= 9007199254740991.0)) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array length");
        return NULL;
    }
    double bytes = shape.length * (double)ta_element_size(shape.type);
    if (bytes > ta_most_bytes) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Array buffer allocation failed");
        return NULL;
    }
    return ta_new_bytes(state, (ta_byte_view){.length = (size_t)bytes, .type = shape.type}, shape.prototype);
}

ta_byte_box *ta_new_byte_array(ta_tinyscript_executor *state, double length, ta_binary64 prototype)
{
    return ta_new_typed(state, (ta_array_shape){length, TA_ELEMENT_UINT8, prototype});
}

/* A new typed array of the box's type holding a copy of count of its elements from start, pushed. */
typedef struct { size_t start, count; } ta_element_range;

static ta_byte_box *ta_new_copy(ta_tinyscript_executor *state, const ta_byte_box *source, ta_element_range range)
{
    /* Nothing moves between safe points: the source's pointers stay good across the allocation. */
    ta_byte_box *copy = ta_new_typed(state, (ta_array_shape){(double)range.count, source->type, ta_pack_value(TA_VOID, 0)});
    size_t size = ta_element_size(source->type);
    if (copy && range.count) ta_copy((void *)(uintptr_t)copy->bytes.data, source->bytes.data + range.start * size, range.count * size);
    return copy;
}

/* The elements of an array-like object stored into a new typed array (23.2.5.1.5), or into an
 * existing one from an offset (set, 23.2.3.26.2). */
/* rest: where a fill that meets an element whose Get or conversion can be guest code leaves the
 * rest, for its caller's driver to await (the target pushed and true), else NULL. */
typedef struct { ta_binary64 source, prototype; ta_byte_box *target; size_t offset; uint8_t type; ta_typed_fill *rest; } ta_byte_fill;

/* A copy of an array's first length elements, pushed: the list IterableToList makes of an array whose
 * iteration is the intrinsic one, which a conversion that changes the array leaves as it was. */
static bool ta_array_snapshot(ta_tinyscript_executor *state, ta_binary64 source, uint64_t length)
{
    /* Nothing is collected between safe points: the copy needs no root while it is filled. */
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    double handle = ta_pop(state);
    for (uint64_t index = 0; index < length; ++index) {
        ta_binary64 element;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = source, .index = index, .getter = true}, &element.bits)) return false;
        ta_array *copy = ta_writable_array(state, ta_array_at(state, handle), handle);
        if (!copy) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        if (!ta_array_put(state, copy, &(ta_map_pair){.key = ta_index_key((double)index), .value = element.bits})) return false;
        copy->length = (uint32_t)index + 1;
    }
    return ta_push_slot(state, ta_pack_value(TA_ARRAY, handle));
}

static bool ta_fill_from_array_like(ta_tinyscript_executor *state, ta_byte_fill *fill)
{
    uint64_t length;
    bool made = !fill->target;
    /* set's targetLength, read before LengthOfArrayLike(src), whose getter may resize the buffer
     * (SetTypedArrayFromArrayLike steps 2 to 6); a retry reads it as the first attempt did. */
    double limit = made ? 0 : (double)ta_count(fill->target);
    if (!ta_replay_snapshot(state, &limit)) return false;
    if (!made && ta_proxy_object(state, fill->source)) {
        /* set from a Proxy: its length and elements are its traps', all of it in taFill (builtins/typed-array.ts). */
        ta_replay_close(state);
        ta_typed_fill rest = {fill->source, ta_pack_value(TA_RECORD, fill->target->ordinary.identity), ta_pack_value(TA_VOID, 0),
            0, -1, (double)fill->offset, true, limit};
        if (ta_replay_fill(state, &rest)) return ta_unsupported(state, "a typed array set from a Proxy");
        return ta_unsupported(state, "a built-in given a Proxy (a native calls no guest code, so it cannot run the traps)");
    }
    if (!ta_array_like_length(state, fill->source, &length)) return false;
    /* The length is the last conversion a retry replays: the elements' run in taFill. */
    ta_replay_close(state);
    if (!fill->target) {
        fill->target = ta_new_typed(state, (ta_array_shape){(double)length, fill->type, fill->prototype});
        if (!fill->target) return false;
    } else if ((double)length + (double)fill->offset > limit)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
    for (uint64_t index = 0; index < length; ++index) {
        ta_binary64 element;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = fill->source, .index = index, .getter = true}, &element.bits)) return false;
        uint8_t kind = ta_tag_kind(element.bits);
        if (kind == TA_ACCESSOR || ta_object_type(kind)) {
            /* Its Get or its conversion can be guest code: a restartable native's rest runs as taFill
             * in bytecode, from this element on (builtins/typed-array.ts). */
            ta_binary64 target = ta_pack_value(TA_RECORD, fill->target->ordinary.identity), source = fill->source;
            if (made && ta_tag_kind(source.bits) == TA_ARRAY) { /* The constructor's and from's list (23.2.5.1.2). */
                if (!ta_array_snapshot(state, source, length)) return false;
                source = ta_pop_slot(state);
            }
            ta_typed_fill rest = {source, target, made ? target : ta_pack_value(TA_VOID, 0),
                (double)index, (double)length, (double)fill->offset, true, limit};
            if (fill->rest) {
                *fill->rest = rest;
                return true;
            }
            if (ta_replay_fill(state, &rest)) return ta_unsupported(state, "a typed array filled from elements that run guest code");
        }
        if (kind == TA_ACCESSOR) return ta_unsupported(state, "a typed array made from an object whose element is an accessor");
        /* A primitive's conversion runs no guest code; an index the length's getter left past a shrunk
         * buffer is no valid index, its value converted and dropped (TypedArraySetElement). */
        uint8_t scratch[8];
        bool valid = fill->offset + index < ta_count(fill->target);
        if (!ta_store_value(state, element, (ta_element_slot){valid ? ta_element_at(fill->target, fill->offset + index) : scratch,
                fill->target->type})) return false;
    }
    return true;
}

/* An object's @@iterator, own or on its chain, as GetMethod finds it: undefined (for null too),
 * and for an array whose iteration the array-like path reads as its iterator would (the intrinsic
 * @@iterator and %ArrayIteratorPrototype%.next) and a typed array; true for a Map, a Set or an
 * iterator. */
static uint64_t ta_iterator_method(ta_tinyscript_executor *state, ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    uint64_t method = ta_tag_prefix(TA_VOID);
    if (kind != TA_RECORD && kind != TA_ARRAY && !ta_callable(object))
        return kind == TA_MAP || kind == TA_SET || kind == TA_ITERATOR ? ta_pack_value(TA_BOOLEAN, 1).bits : method;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    ta_chain_lookup(state, (ta_key_query){object, &key}, &method);
    if (kind == TA_ARRAY && ta_visit_plain_iteration(state, object, (ta_binary64){.bits = method})) return ta_tag_prefix(TA_VOID);
    return ta_tag_kind(method) == TA_NULL ? ta_tag_prefix(TA_VOID) : method;
}

/* The elements of a typed array converted into another's from an offset (an element index). The
 * source is read first when the two share a store, so an overlap converts the old values. */
typedef struct { ta_byte_box *target; const ta_byte_box *source; size_t offset; } ta_element_copy;

static bool ta_copy_elements(ta_tinyscript_executor *state, const ta_element_copy *copy)
{
    ta_byte_box *target = copy->target;
    const ta_byte_box *source = copy->source;
    if (ta_bigint_type(source->type) != ta_bigint_type(target->type)) /* [[ContentType]] differs (23.2.5.1.2, 23.2.3.26.1). */
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot mix BigInt and other types, use explicit conversions");
    size_t count = ta_count(source);
    if (!count) return true;
    /* The same type, or BigInt64 and BigUint64, whose 64 bits convert to themselves: a byte copy. */
    if (source->type == target->type || ta_bigint_type(source->type)) {
        uint8_t *to = ta_element_at(target, copy->offset);
        const uint8_t *from = source->bytes.data;
        size_t bytes = source->bytes.length;
        if (to < from) for (size_t index = 0; index < bytes; ++index) to[index] = from[index];
        else for (size_t index = bytes; index > 0; --index) to[index - 1] = from[index - 1];
        return true;
    }
    const uint8_t *from = source->bytes.data;
    if (source->store && source->store == target->store) {
        uint8_t *saved = ta_allocate(ta_heap_arena(state), source->bytes.length, 1);
        if (!saved) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        ta_copy(saved, source->bytes.data, source->bytes.length);
        from = saved;
    }
    size_t size = ta_element_size(source->type);
    for (size_t index = 0; index < count; ++index)
        ta_element_store(ta_element_at(target, copy->offset + index), target->type, ta_element_number(from + index * size, source->type));
    return true;
}

/* The elements of an object for a new typed array of the type and prototype, pushed (23.2.5.1.2 to 23.2.5.1.5). */
static bool ta_bytes_from_object(ta_tinyscript_executor *state, const ta_byte_fill *request)
{
    const ta_byte_box *source = ta_byte_array_at(state, request->source);
    if (source && ta_out_of_bounds(source)) return ta_bounds_error(state, source);
    if (source) {
        ta_byte_box *made = ta_new_typed(state, (ta_array_shape){(double)ta_count(source), request->type, request->prototype});
        return made && ta_copy_elements(state, &(ta_element_copy){made, ta_byte_array_at(state, request->source), 0});
    }
    uint64_t method = ta_iterator_method(state, request->source);
    uint8_t method_kind = ta_tag_kind(method);
    if (method_kind == TA_ACCESSOR || method_kind == TA_BOOLEAN || ta_callable((ta_binary64){.bits = method}))
        return ta_unsupported(state, "a typed array made from an iterable other than an Array or a typed array");
    if (method_kind != TA_VOID) /* GetMethod (7.3.11): neither undefined, null nor callable. */
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.iterator is not a function");
    ta_byte_fill fill = *request;
    fill.target = NULL;
    uint32_t depth = ta_stack_depth(state);
    if (!ta_fill_from_array_like(state, &fill)) return false;
    return ta_stack_depth(state) == depth + 1 || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

/* ToIndex (7.1.22) of a value, undefined as 0: a RangeError for a negative index or one past 2^53 - 1. */
bool ta_index_of(ta_tinyscript_executor *state, ta_binary64 value, double *index)
{
    *index = 0;
    if (ta_tag_kind(value.bits) == TA_VOID) return true;
    if (!ta_integer_of(state, value, index)) return false;
    if (*index < 0 || *index > 9007199254740991.0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array buffer index");
    return true;
}

/* new Int8Array(buffer, byteOffset, length) and the others (23.2.5.1.3): a view of the buffer's
 * bytes, pushed. The offset is a multiple of the element size, and so is the rest of the buffer
 * when no length is given. */
typedef struct { ta_binary64 buffer, prototype; ta_native_arguments args; uint8_t type; } ta_buffer_view;

static bool ta_bytes_of_buffer(ta_tinyscript_executor *state, const ta_buffer_view *view)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = view->args;
    double size = (double)ta_element_size(view->type), offset, length = 0;
    if (!ta_index_of(state, args.count > 1 ? args.values[1] : undefined, &offset)) return false;
    if (offset - ta_round_integral(TA_OP_F64_FLOOR, offset / size) * size != 0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "start offset of the typed array should be a multiple of its element size");
    bool rest = args.count < 3 || ta_tag_kind(args.values[2].bits) == TA_VOID;
    if (!rest && !ta_index_of(state, args.values[2], &length)) return false;
    ta_replay_close(state);
    const ta_buffer_box *buffer = ta_buffer_at(state, view->buffer);
    if (buffer->detached) return ta_detached_error(state);
    double bytes = buffer->length;
    bool tracking = rest && buffer->resizable;
    if (tracking) { /* A length-tracking view: whole elements from the offset to the end, as long as the buffer is. */
        if (offset > bytes) return ta_language_error(state, TA_ERROR_RANGEERROR, "Start offset is outside the bounds of the buffer");
        length = ta_round_integral(TA_OP_F64_FLOOR, (bytes - offset) / size) * size;
    } else if (rest) {
        if (bytes - ta_round_integral(TA_OP_F64_FLOOR, bytes / size) * size != 0)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "byte length of the typed array should be a multiple of its element size");
        if (offset > bytes) return ta_language_error(state, TA_ERROR_RANGEERROR, "Start offset is outside the bounds of the buffer");
        length = bytes - offset;
    } else {
        length *= size;
        if (offset + length > bytes) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array length");
    }
    return ta_new_bytes(state, (ta_byte_view){(size_t)length, buffer->store, (uint32_t)offset, (uint32_t)ta_unpack_scalar(view->buffer),
        view->type, tracking}, view->prototype) != NULL;
}

bool ta_typedarray_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    int type = ta_typedarray_type(call->id);
    if (type < 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_native_arguments args = call->args;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), prototype = ta_pack_value(TA_VOID, 0);
    bool object = ta_object_type(ta_tag_kind(first.bits));
    /* A length is converted by ToIndex (7.1.22) before the new target's prototype is read (23.2.5.1 step 6). */
    double length = 0;
    if (!object && ta_tag_kind(first.bits) != TA_VOID && !ta_integer_of(state, first, &length)) return false;
    if (call->receiver.bits != ta_pack_value(TA_NATIVE, call->id).bits &&
        !ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    if (ta_buffer_at(state, first)) return ta_bytes_of_buffer(state, &(ta_buffer_view){first, prototype, args, (uint8_t)type});
    if (!object) ta_replay_close(state);
    if (object) return ta_bytes_from_object(state, &(ta_byte_fill){.source = first, .prototype = prototype, .type = (uint8_t)type});
    return ta_new_typed(state, (ta_array_shape){length, (uint8_t)type, prototype}) != NULL;
}

/* %TypedArray%.from and of (23.2.2.1, 23.2.2.2): this must be one of the typed array constructors. */
static bool ta_typedarray_static(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    int type = ta_tag_kind(receiver.bits) == TA_NATIVE ? ta_typedarray_type((uint32_t)ta_unpack_scalar(receiver)) : -1;
    if (receiver.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TYPEDARRAY).bits)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Abstract class TypedArray not directly constructable");
    if (type < 0) /* A TypeError for a value that is no constructor; another constructor would run guest code. */
        return ta_require_constructor(state, receiver) &&
            ta_unsupported(state, "a typed array method's static from a constructor other than a typed array's");
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (call->id == TA_NATIVE_STATIC_TYPEDARRAY_OF) {
        ta_byte_box *made = ta_new_typed(state, (ta_array_shape){args.count, (uint8_t)type, undefined});
        if (!made) return false;
        for (uint32_t index = 0; index < args.count; ++index)
            if (!ta_store_value(state, args.values[index], (ta_element_slot){ta_element_at(made, index), (uint8_t)type})) return false;
        return true;
    }
    ta_binary64 source = args.count ? args.values[0] : undefined;
    if (args.count > 1 && ta_tag_kind(args.values[1].bits) != TA_VOID)
        return ta_callable(args.values[1]) ? ta_unsupported(state, "a typed array's from with a mapping function (a native calls no guest code)")
                                           : ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "from requires an array-like or iterable");
    if (kind == TA_STRING) return ta_unsupported(state, "a typed array's from of a string, an iterable");
    if (!ta_object_type(kind)) return ta_new_typed(state, (ta_array_shape){0, (uint8_t)type, undefined}) != NULL; /* No length: empty. */
    return ta_bytes_from_object(state, &(ta_byte_fill){.source = source, .prototype = undefined, .type = (uint8_t)type});
}

/* The first length elements of a typed array, as a method read its length on entry: those its
 * buffer no longer holds (detached or shrunk since, by an argument's conversion) are undefined. */
typedef struct { const ta_byte_box *box; size_t length; } ta_element_scan;

/* The elements joined by the separator text (a raw reference), pushed (23.2.3.18); an undefined
 * element is the empty string. */
static bool ta_join_elements(ta_tinyscript_executor *state, const ta_element_scan *scan, double separator)
{
    const ta_byte_box *box = scan->box;
    uint32_t first = ta_stack_depth(state);
    ta_join_levels levels = {0};
    size_t present = ta_present(box), size = ta_element_size(box->type);
    const uint8_t *data = box->bytes.data;
    uint8_t type = box->type;
    for (size_t index = 0; index < scan->length; ++index) {
        uint32_t before = ta_stack_depth(state);
        if (index && !ta_push(state, separator)) return false;
        if (index >= present) {
            if (!ta_join_levels_settle(state, &levels, ta_stack_depth(state) - before)) return false;
            continue;
        }
        /* A Number's or BigInt's text allocates, but nothing moves between safe points: data stays good. */
        if (ta_bigint_type(type)) {
            if (!ta_push_element(state, box, index) || !ta_value_string(state, ta_pop_slot(state))) return false;
        } else if (!ta_value_string(state, ta_pack_value(TA_NUMBER, ta_element_number(data + index * size, type)))) return false;
        if (!ta_join_levels_settle(state, &levels, ta_stack_depth(state) - before)) return false;
    }
    return ta_join_text_parts(state, first);
}

bool ta_typedarray_text(ta_tinyscript_executor *state, const ta_record *record)
{
    const ta_byte_box *box = (const ta_byte_box *)record;
    return ta_join_elements(state, &(ta_element_scan){box, ta_count(box)}, (double)INT32_MIN + 1 + ',');
}

/* The 64 bits a BigInt has as an element of the BigInt type, or false when no element of the type
 * equals it (it is out of the type's range). */
static bool ta_bigint_element_bits(const ta_bigint *integer, uint8_t type, uint64_t *bits)
{
    if (!integer || integer->count > 2) return false;
    uint64_t magnitude = (integer->count ? integer->limbs[0] : 0) | (integer->count > 1 ? (uint64_t)integer->limbs[1] << 32 : 0);
    bool negative = integer->negative && magnitude;
    if (type == TA_ELEMENT_BIGUINT64) {
        *bits = magnitude;
        return !negative;
    }
    uint64_t sign = UINT64_C(1) << 63;
    *bits = negative ? 0 - magnitude : magnitude;
    return negative ? magnitude <= sign : magnitude < sign;
}

/* A search of a BigInt typed array for a BigInt, from start in the direction (-1 for lastIndexOf):
 * strict equality and SameValueZero agree on BigInts, among the first count elements. The index
 * pushed, or -1. */
typedef struct { ta_binary64 search; double start; double count; int direction; } ta_bigint_search;

static bool ta_search_bigints(ta_tinyscript_executor *state, const ta_byte_box *box, ta_bigint_search search)
{
    uint64_t wanted;
    double count = search.count;
    if (ta_tag_kind(search.search.bits) == TA_BIGINT && ta_bigint_element_bits(ta_bigint_at(state, ta_unpack_scalar(search.search)), box->type, &wanted))
        for (double index = search.start; index >= 0 && index < count; index += search.direction)
            if (ta_element_bits(ta_element_at(box, (size_t)index), 8) == wanted) return ta_push(state, index);
    return ta_push(state, -1);
}

/* An element search: includes, indexOf and lastIndexOf (23.2.3.16, 23.2.3.17, 23.2.3.20). includes
 * finds NaN (SameValueZero); the others use strict equality. */
static bool ta_search_elements(ta_tinyscript_executor *state, const ta_typedarray_call *call, const ta_element_scan *scan)
{
    uint32_t id = call->id;
    ta_native_arguments args = call->args;
    const ta_byte_box *box = scan->box;
    bool includes = id == TA_NATIVE_PROTO_TYPEDARRAY_INCLUDES, last = id == TA_NATIVE_PROTO_TYPEDARRAY_LASTINDEXOF;
    ta_binary64 missing = includes ? ta_pack_value(TA_BOOLEAN, 0) : ta_pack_value(TA_NUMBER, -1);
    size_t count = scan->length;
    if (!count) return ta_push_slot(state, missing);
    double start = last ? (double)count - 1 : 0;
    if (args.count > 1) { /* A fromIndex given, undefined too, is converted (0 for undefined). */
        if (!ta_integer_of(state, args.values[1], &start)) return false;
        if (last) start = start < 0 ? (double)count + start : (start > (double)count - 1 ? (double)count - 1 : start);
        else if (start < 0) start = (double)count + start < 0 ? 0 : (double)count + start;
    }
    ta_binary64 search = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    /* The elements past those the buffer still holds are undefined: includes finds undefined among
     * them; indexOf and lastIndexOf skip them (HasProperty is false). */
    size_t present = ta_present(box);
    if (includes && ta_tag_kind(search.bits) == TA_VOID)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, (start > (double)present ? start : (double)present) < (double)count));
    if (last && start >= (double)present) start = (double)present - 1;
    if (present < count) count = present;
    if (ta_bigint_type(box->type)) {
        if (!ta_search_bigints(state, box, (ta_bigint_search){search, start, (double)count, last ? -1 : 1})) return false;
        if (!includes) return true;
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, ta_pop(state) >= 0));
    }
    if (ta_tag_kind(search.bits) != TA_NUMBER) return ta_push_slot(state, missing);
    double wanted = search.number;
    bool nan = wanted != wanted;
    if (nan && !includes) return ta_push_slot(state, missing);
    if (last) {
        for (double index = start; index >= 0; --index) {
            double element = ta_element_number(ta_element_at(box, (size_t)index), box->type);
            if (element == wanted) return ta_push_slot(state, ta_pack_value(TA_NUMBER, index));
        }
    } else {
        for (double index = start; index < (double)count; ++index) {
            double element = ta_element_number(ta_element_at(box, (size_t)index), box->type);
            if (element == wanted || (nan && element != element))
                return ta_push_slot(state, includes ? ta_pack_value(TA_BOOLEAN, 1) : ta_pack_value(TA_NUMBER, index));
        }
    }
    return ta_push_slot(state, missing);
}

/* Swaps two elements of size bytes. */
static void ta_swap_elements(uint8_t *left, uint8_t *right, size_t size)
{
    for (size_t index = 0; index < size; ++index) {
        uint8_t byte = left[index];
        left[index] = right[index];
        right[index] = byte;
    }
}

/* The default comparison of a typed array's sort (23.2.4.7): numeric, -0 before +0, NaN last. */
static bool ta_element_before(double left, double right)
{
    if (right != right) return left == left;
    if (left != left) return false;
    if (left == 0 && right == 0) return 1 / left < 0 && 1 / right > 0;
    return left < right;
}

/* A heap of elements for sort: the data, the element size and the type. */
typedef struct { uint8_t *data; size_t size; uint8_t type; } ta_element_heap;

/* Whether the heap's element at left sorts before the one at right: BigInts by their 64 bits,
 * signed or not, the others as ta_element_before orders Numbers. */
typedef struct { size_t left, right; } ta_element_pair;

static bool ta_heap_before(const ta_element_heap *heap, ta_element_pair pair)
{
    const uint8_t *left = heap->data + pair.left * heap->size, *right = heap->data + pair.right * heap->size;
    if (heap->type == TA_ELEMENT_BIGINT64) return (int64_t)ta_element_bits(left, 8) < (int64_t)ta_element_bits(right, 8);
    if (heap->type == TA_ELEMENT_BIGUINT64) return ta_element_bits(left, 8) < ta_element_bits(right, 8);
    return ta_element_before(ta_element_number(left, heap->type), ta_element_number(right, heap->type));
}

static void ta_sift_down(const ta_element_heap *heap, size_t root, size_t end)
{
    size_t size = heap->size;
    for (size_t parent = root; 2 * parent + 1 < end; ) {
        size_t child = 2 * parent + 1;
        if (child + 1 < end && ta_heap_before(heap, (ta_element_pair){child, child + 1})) ++child;
        if (!ta_heap_before(heap, (ta_element_pair){parent, child})) return;
        ta_swap_elements(heap->data + parent * size, heap->data + child * size, size);
        parent = child;
    }
}

/* sort and toSorted with no comparator: a Uint8Array by counting, the others by heap sort in place. */
static void ta_sort_elements(ta_byte_box *box)
{
    size_t count = ta_count(box);
    uint8_t *data = (uint8_t *)(uintptr_t)box->bytes.data;
    if (box->type == TA_ELEMENT_UINT8) {
        uint32_t counts[256] = {0};
        for (size_t index = 0; index < count; ++index) ++counts[data[index]];
        size_t at = 0;
        for (unsigned value = 0; value < 256; ++value)
            for (uint32_t times = counts[value]; times; --times) data[at++] = (uint8_t)value;
        return;
    }
    ta_element_heap heap = {data, ta_element_size(box->type), box->type};
    for (size_t root = count / 2; root-- > 0; ) ta_sift_down(&heap, root, count);
    for (size_t end = count; end > 1; ) {
        --end;
        ta_swap_elements(data, data + end * heap.size, heap.size);
        ta_sift_down(&heap, 0, end);
    }
}

static void ta_reverse_elements(ta_byte_box *box)
{
    size_t size = ta_element_size(box->type);
    for (size_t low = 0, high = ta_count(box); low + 1 < high; ++low, --high)
        ta_swap_elements(ta_element_at(box, low), ta_element_at(box, high - 1), size);
}

/* Moves count bytes within one store, overlapping or not (copyWithin). */
static void ta_move_bytes(uint8_t *destination, const uint8_t *source, size_t count)
{
    if (destination < source)
        for (size_t index = 0; index < count; ++index) destination[index] = source[index];
    else
        for (size_t index = count; index > 0; --index) destination[index - 1] = source[index - 1];
}

/* set (23.2.3.26): a typed array's elements, or an array-like's elements converted, from the offset. */
static bool ta_set_elements(ta_tinyscript_executor *state, ta_byte_box *target, ta_native_arguments args)
{
    ta_binary64 source = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    double offset = 0;
    if (args.count > 1 && !ta_integer_of(state, args.values[1], &offset)) return false;
    if (offset < 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
    /* MakeTypedArrayWithBufferWitnessRecord after ToIntegerOrInfinity(offset), which may detach or shrink;
     * a retry after the source's length getter checks the target as the first attempt found it. */
    double outside = ta_out_of_bounds(target);
    if (!ta_replay_snapshot(state, &outside)) return false;
    if (outside != 0) return ta_bounds_error(state, target);
    const ta_byte_box *elements = ta_byte_array_at(state, source);
    if (elements && ta_out_of_bounds(elements)) return ta_bounds_error(state, elements);
    if (elements) {
        if ((double)ta_count(elements) + offset > (double)ta_count(target))
            return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
        return ta_copy_elements(state, &(ta_element_copy){target, elements, (size_t)offset}) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert undefined or null to object");
    if (!ta_object_type(kind) && kind != TA_STRING) {
        /* ToObject(source): a wrapper whose length and elements, if any, its prototype's chain holds. */
        if (!ta_get_primitive_prototype(state, kind)) return false;
        const ta_record *prototype = ta_record_at(state, ta_pop(state));
        if (!prototype || !ta_new_boxed_record(state, prototype, source)) return false;
        source = ta_pack_value(TA_RECORD, ta_pop(state));
    }
    ta_byte_fill fill = {.source = source, .target = target, .offset = offset > ta_most_bytes ? (size_t)ta_most_bytes + 1 : (size_t)offset};
    return ta_fill_from_array_like(state, &fill) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_bytes_getter(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver)
{
    /* The getters read a view out of bounds as empty, its byteOffset 0 (23.2.3.2 to 23.2.3.21), and
     * do not throw: only the receiver's kind is checked. */
    const ta_byte_box *box = ta_byte_array_at(state, receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
    if (id == TA_NATIVE_GET_TYPEDARRAY_BUFFER) {
        if (!ta_view_buffer(state, receiver)) return false;
        return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_byte_array_at(state, receiver)->buffer));
    }
    double value = id == TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET ? (box->out_of_bounds ? 0 : box->offset) : id == TA_NATIVE_GET_TYPEDARRAY_BYTELENGTH ?
        (double)box->bytes.length : (double)ta_count(box);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, value));
}

/* A property of an object for SpeciesConstructor, raw; a guest getter is refused, and ArrayBuffer's
 * and %TypedArray%'s own @@species getters answer their receiver. */
static bool ta_species_read(ta_tinyscript_executor *state, ta_key_query query, ta_binary64 *value)
{
    ta_binary64 holder = query.receiver, object = holder;
    if (!ta_function_properties(state, &object)) return false;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){object, query.key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        ta_accessor_descriptor accessor;
        if (!ta_accessor_pair(state, raw, &accessor) || (accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_ARRAYBUFFER_SPECIES).bits &&
            accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_SHAREDARRAYBUFFER_SPECIES).bits &&
            accessor.get.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_SPECIES).bits))
            return ta_unsupported(state, "a constructor or species that is a guest accessor (a native calls no guest code)");
        raw = holder.bits;
    }
    value->bits = raw;
    return true;
}

/* SpeciesConstructor (7.3.22) for ArrayBuffer's slice and a typed array's subarray, which must
 * answer the default constructor, standard: a constructor or species that is undefined, or null
 * for the species, or the default itself. Any other constructor would be called, which a native
 * does not do: UNSUPPORTED; a constructor that is not an object, or a species that is not a
 * function, is a TypeError. */
static bool ta_default_species(ta_tinyscript_executor *state, ta_binary64 receiver, ta_binary64 standard)
{
    ta_key name = ta_fixed_key(TA_FIELD_CONSTRUCTOR), species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    ta_binary64 constructor, found;
    if (!ta_species_read(state, (ta_key_query){receiver, &name}, &constructor)) return false;
    uint8_t kind = ta_tag_kind(constructor.bits);
    if (kind == TA_VOID) return true;
    if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object.constructor is not an object");
    if (!ta_species_read(state, (ta_key_query){constructor, &species}, &found)) return false;
    kind = ta_tag_kind(found.bits);
    if (kind == TA_VOID || kind == TA_NULL || found.bits == standard.bits) return true;
    if (!ta_callable(found)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object.constructor[Symbol.species] is not a constructor");
    return ta_unsupported(state, "a species constructor other than the default (a native calls no guest code)");
}

/* The methods that make a new typed array or change one: fill, copyWithin, reverse, slice,
 * subarray, sort, toReversed, toSorted and with. */
static bool ta_bytes_change(ta_tinyscript_executor *state, const ta_typedarray_call *call, size_t length)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    ta_byte_box *box = ta_byte_array_at(state, receiver);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = args.count ? args.values[0] : undefined, second = args.count > 1 ? args.values[1] : undefined;
    ta_binary64 third = args.count > 2 ? args.values[2] : undefined;
    size_t size = ta_element_size(box->type);
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_FILL: {
            /* The value is converted first (ToNumber, or ToBigInt for a BigInt type), once; after the
             * conversions the array is checked again and the end kept inside it (23.2.3.10 steps 15 to 18). */
            uint8_t element[8];
            size_t start = 0, end = length;
            if (!ta_store_value(state, first, (ta_element_slot){element, box->type}) ||
                !ta_relative_argument(state, second, (ta_relative_index){length, &start}) ||
                !ta_relative_argument(state, third, (ta_relative_index){length, &end})) return false;
            if (ta_out_of_bounds(box)) return ta_bounds_error(state, box);
            if (end > ta_count(box)) end = ta_count(box);
            for (size_t index = start; index < end; ++index) ta_copy(ta_element_at(box, index), element, size);
            return ta_push_slot(state, receiver);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_COPYWITHIN: {
            size_t target = 0, start = 0, end = length;
            if (!ta_relative_argument(state, first, (ta_relative_index){length, &target}) || !ta_relative_argument(state, second, (ta_relative_index){length, &start}) ||
                !ta_relative_argument(state, third, (ta_relative_index){length, &end})) return false;
            size_t count = end > start ? end - start : 0;
            if (count > length - target) count = length - target;
            if (!count) return ta_push_slot(state, receiver);
            /* Checked again after the conversions, and the copy kept inside what the buffer holds now
             * (23.2.3.6 step 17). */
            if (ta_out_of_bounds(box)) return ta_bounds_error(state, box);
            size_t present = ta_count(box);
            count = start >= present || target >= present ? 0 : count;
            if (count > present - start) count = present - start;
            if (count > present - target) count = present - target;
            if (count) ta_move_bytes(ta_element_at(box, target), ta_element_at(box, start), count * size);
            return ta_push_slot(state, receiver);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_REVERSE:
            ta_reverse_elements(box);
            return ta_push_slot(state, receiver);
        case TA_NATIVE_PROTO_TYPEDARRAY_SLICE: case TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY: {
            size_t start = 0, end = length;
            if (!ta_relative_argument(state, first, (ta_relative_index){length, &start}) || !ta_relative_argument(state, second, (ta_relative_index){length, &end})) return false;
            size_t count = end > start ? end - start : 0;
            if (id == TA_NATIVE_PROTO_TYPEDARRAY_SLICE) {
                /* A species constructor other than the default is read after the conversions (23.2.3.27
                 * step 13) and may be guest code: the rest runs as taSlice in bytecode; outside a
                 * restartable native, one is refused, never replaced by the default. */
                if (!ta_typed_default_species(state, receiver)) {
                    if (ta_replay_slice(state, (ta_typed_range){(double)start, (double)count}))
                        return ta_unsupported(state, "a typed array sliced with a species constructor other than the default");
                    if (!ta_default_species(state, receiver, ta_pack_value(TA_NATIVE, ta_element_constructors[box->type]))) return false;
                }
                /* The new array has count elements; after the conversions the receiver is checked
                 * again and only what it still holds is copied (23.2.3.27 step 14). */
                ta_byte_box *copy = ta_new_typed(state, (ta_array_shape){(double)count, box->type, undefined});
                if (!copy || !count) return copy != NULL;
                if (ta_out_of_bounds(box)) return ta_bounds_error(state, box);
                size_t present = ta_count(box), copied = start >= present ? 0 : (end < present ? end : present) - start;
                if (copied) ta_copy((void *)(uintptr_t)copy->bytes.data, box->bytes.data + start * size, copied * size);
                return true;
            }
            /* A view of the same store and ArrayBuffer (23.2.3.30), which is made now if it was not:
             * two views of one store must answer the same buffer. The species constructor must be
             * the default (23.2.3.30 step 17). */
            if (!ta_default_species(state, receiver, ta_pack_value(TA_NATIVE, ta_element_constructors[box->type])) ||
                !ta_view_buffer(state, receiver)) return false;
            box = ta_byte_array_at(state, receiver);
            /* A length-tracking receiver with no end makes a length-tracking view; either must start
             * inside the buffer, and a fixed one end inside it (23.2.5.1.3). */
            const ta_buffer_box *buffer = ta_buffer_at(state, ta_pack_value(TA_RECORD, box->buffer));
            bool tracking = box->tracking && ta_tag_kind(second.bits) == TA_VOID;
            size_t offset = box->offset + start * size;
            if (buffer->detached) return ta_detached_error(state);
            if (offset > buffer->length || (!tracking && offset + count * size > buffer->length))
                return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array length");
            if (tracking) count = (buffer->length - offset) / size;
            return ta_new_bytes(state, (ta_byte_view){count * size, box->store, (uint32_t)offset, box->buffer, box->type, tracking},
                undefined) != NULL;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_SORT: case TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED: {
            if (ta_tag_kind(first.bits) != TA_VOID)
                return ta_callable(first) ? ta_unsupported(state, "sorting a typed array by a comparator (a native calls no guest code)")
                                          : ta_language_error(state, TA_ERROR_TYPEERROR, "The comparison function must be either a function or undefined");
            if (id == TA_NATIVE_PROTO_TYPEDARRAY_SORT) {
                ta_sort_elements(box);
                return ta_push_slot(state, receiver);
            }
            ta_byte_box *copy = ta_new_copy(state, box, (ta_element_range){0, length});
            if (copy) ta_sort_elements(copy);
            return copy != NULL;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_TOREVERSED: {
            ta_byte_box *copy = ta_new_copy(state, box, (ta_element_range){0, length});
            if (copy) ta_reverse_elements(copy);
            return copy != NULL;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_WITH: {
            double relative;
            uint8_t element[8];
            if (!ta_integer_of(state, first, &relative) || !ta_store_value(state, second, (ta_element_slot){element, box->type})) return false;
            /* The index is relative to the length on entry and must be valid now, after the
             * conversions (23.2.3.36 step 9); the copy has the entry's length, and an element the
             * receiver no longer holds is undefined: NaN, 0 for an integer type, a TypeError for BigInt. */
            double index = relative >= 0 ? relative : (double)length + relative;
            size_t present = ta_present(box);
            if (!(index >= 0 && index < (double)present)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array index");
            if (present < length && ta_bigint_type(box->type))
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert undefined to a BigInt");
            uint8_t missing[8];
            if (present < length && !ta_store_value(state, undefined, (ta_element_slot){missing, box->type})) return false;
            ta_byte_box *copy = ta_new_typed(state, (ta_array_shape){(double)length, box->type, undefined});
            if (!copy) return false;
            size_t kept = present < length ? present : length;
            if (kept) ta_copy((void *)(uintptr_t)copy->bytes.data, box->bytes.data, kept * size);
            for (size_t at = kept; at < length; ++at) ta_copy(ta_element_at(copy, at), missing, size);
            if (index < (double)length) ta_copy(ta_element_at(copy, (size_t)index), element, size); /* Grown: past the copy. */
            return true;
        }
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

bool ta_typedarray_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    if (id == TA_NATIVE_STATIC_TYPEDARRAY_FROM || id == TA_NATIVE_STATIC_TYPEDARRAY_OF) return ta_typedarray_static(state, call);
    if (ta_base64_native(id)) return ta_base64_method(state, call);
    if (id >= TA_NATIVE_GET_TYPEDARRAY_BUFFER && id <= TA_NATIVE_GET_TYPEDARRAY_LENGTH) return ta_bytes_getter(state, id, receiver);
    /* get %TypedArray%.prototype[@@toStringTag] (23.2.3.38): the receiver's [[TypedArrayName]], and undefined, not a
     * TypeError, for any value that is not a typed array. */
    if (id == TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG) {
        const ta_byte_box *tagged = ta_byte_array_at(state, receiver);
        return tagged ? ta_ascii_value(state, ta_text(ta_element_names[tagged->type])) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    /* The length on entry, from before any argument's conversion: a retry after a guest valueOf
     * that detached or resized the buffer gets the first attempt's (d-native-coercion-replay). A
     * subarray of a receiver out of bounds starts from 0; the others throw. */
    ta_byte_box *box = ta_byte_array_at(state, receiver);
    if (!box) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
    double entry = ta_out_of_bounds(box) ? (id == TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY ? 0 : -1) : (double)ta_count(box);
    if (!ta_replay_snapshot(state, &entry)) return false;
    /* set converts its offset first and checks the target's bounds after (23.2.3.26). */
    if (entry < 0 && id != TA_NATIVE_PROTO_TYPEDARRAY_SET) return ta_bounds_error(state, box);
    size_t length = entry < 0 ? 0 : (size_t)entry;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    /* ValidateTypedArray for a write: the methods that change the receiver refuse an immutable one
     * before they read an argument; sort checks its comparator first. */
    bool writes = id == TA_NATIVE_PROTO_TYPEDARRAY_FILL || id == TA_NATIVE_PROTO_TYPEDARRAY_COPYWITHIN ||
        id == TA_NATIVE_PROTO_TYPEDARRAY_REVERSE || id == TA_NATIVE_PROTO_TYPEDARRAY_SET ||
        (id == TA_NATIVE_PROTO_TYPEDARRAY_SORT && (ta_tag_kind(first.bits) == TA_VOID || ta_callable(first)));
    if (writes && box->immutable) return ta_immutable_error(state);
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_AT: {
            double relative;
            if (!ta_integer_of(state, first, &relative)) return false;
            double index = relative >= 0 ? relative : (double)length + relative;
            if (!(index >= 0 && index < (double)length && index < (double)ta_present(box))) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            return ta_push_element(state, box, (size_t)index);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_INCLUDES: case TA_NATIVE_PROTO_TYPEDARRAY_INDEXOF: case TA_NATIVE_PROTO_TYPEDARRAY_LASTINDEXOF:
            return ta_search_elements(state, call, &(ta_element_scan){box, length});
        case TA_NATIVE_PROTO_TYPEDARRAY_JOIN: {
            double separator = (double)INT32_MIN + 1 + ',';
            if (ta_tag_kind(first.bits) != TA_VOID) {
                if (ta_tag_kind(first.bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
                if (!ta_value_string(state, first)) return false;
                separator = ta_pop(state);
            }
            return ta_join_elements(state, &(ta_element_scan){box, length}, separator);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_KEYS: return ta_generic_array_iterator(state, receiver, TA_ITER_KEYS);
        case TA_NATIVE_PROTO_TYPEDARRAY_VALUES: return ta_generic_array_iterator(state, receiver, TA_ITER_VALUES);
        case TA_NATIVE_PROTO_TYPEDARRAY_ENTRIES: return ta_generic_array_iterator(state, receiver, TA_ITER_ENTRIES);
        case TA_NATIVE_PROTO_TYPEDARRAY_SET: return ta_set_elements(state, box, args);
        default: return ta_bytes_change(state, call, length);
    }
}

/* Whether a numeric key is a valid integer index of the typed array (IsValidIntegerIndex, 10.4.5.14);
 * the string "-0" never is. */
static bool ta_valid_index(const ta_byte_box *box, const ta_key *key)
{
    double index = key->value;
    return key->type == TA_NUMBER && index >= 0 && index < (double)ta_count(box) && index == (double)(size_t)index;
}

bool ta_typed_valid_index(const ta_record *record, const ta_key *key)
{
    return ta_valid_index((const ta_byte_box *)record, key);
}

bool ta_typedarray_store(ta_tinyscript_executor *state, ta_record *record, const ta_map_pair *pair)
{
    /* TypedArraySetElement (10.4.5.16): converted first, then stored if the index is still valid. A
     * conversion runs no guest code and moves nothing, so the record stays good. */
    const ta_byte_box *box = (const ta_byte_box *)record;
    if (box->immutable) return ta_immutable_error(state); /* Its [[Set]] is false, before any conversion. */
    uint8_t buffer[8];
    if (!ta_store_value(state, (ta_binary64){.bits = pair->value}, (ta_element_slot){buffer, box->type})) return false;
    if (ta_valid_index(box, &pair->key)) ta_copy(ta_element_at(box, (size_t)pair->key.value), buffer, ta_element_size(box->type));
    return true;
}

bool ta_typed_get(ta_tinyscript_executor *state, ta_typed_element element, uint64_t *value)
{
    const ta_byte_box *box = (const ta_byte_box *)element.record;
    const ta_key *key = element.key;
    *value = ta_tag_prefix(TA_VOID);
    if (!ta_valid_index(box, key)) return true;
    if (!ta_push_element(state, box, (size_t)key->value)) return false;
    *value = ta_pop_slot(state).bits;
    return true;
}

bool ta_typedarray_access(ta_tinyscript_executor *state, const ta_typed_access *access)
{
    const ta_byte_box *box = ta_byte_array_at(state, access->receiver);
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool valid = ta_valid_index(box, access->key);
    if (access->intrinsic == TA_INTRINSIC_PROPERTY_HAS) return ta_push(state, valid);
    if (access->intrinsic != TA_INTRINSIC_PROPERTY_WRITE)
        return valid ? ta_push_element(state, box, (size_t)access->key->value) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    /* An immutable one's [[Set]] is false for every numeric key, whatever the receiver; a strict
     * assignment throws. */
    if (box->immutable) return ta_immutable_error(state);
    /* [[Set]] (10.4.5.5) with another receiver: an invalid index is ignored; a valid one is an
     * ordinary set on that receiver (OrdinarySet, as Reflect.set makes it). */
    if (access->target.bits != access->receiver.bits) {
        ta_binary64 result;
        if (!ta_set_property_on(state, (ta_set_request){access->receiver, access->target,
                &(ta_map_pair){.key = *access->key, .value = access->value.bits}}, &result)) return false;
        if (result.bits == ta_receiver_traps().bits)
            return ta_unsupported(state, "a typed array's element set onto a Proxy receiver whose traps define it, from a built-in");
        if (result.bits == ta_pack_value(TA_BOOLEAN, 0).bits)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot assign to this property of the receiver");
        return ta_push_slot(state, access->value);
    }
    /* An object's ToNumber or ToBigInt may be guest code: TypedArraySetElement runs as a restartable
     * native, called as a Proxy's set trap is, with (O, key, value), which replays the conversion. */
    if (access->call && ta_object_type(ta_tag_kind(access->value.bits))) {
        ta_binary64 key = ta_pack_value(TA_NUMBER, access->key->type == TA_NUMBER ? access->key->value : 0.0 / 0.0); /* "-0": never valid. */
        *access->call = (ta_accessor_call){.receiver = access->receiver, .target = ta_pack_value(TA_NATIVE, TA_NATIVE_TYPEDARRAY_SET_ELEMENT),
            .trap = TA_TRAP_SET, .arity = 3};
        return ta_push_slot(state, access->receiver) && ta_push_slot(state, key) && ta_push_slot(state, access->value) &&
            ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    ta_record *record = ta_writable_record(state, &ta_byte_array_at(state, access->receiver)->ordinary);
    if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    return ta_typedarray_store(state, record, &(ta_map_pair){.key = *access->key, .value = access->value.bits}) &&
        ta_push_slot(state, access->value);
}

double ta_typed_length(const ta_tinyscript_executor *state, ta_binary64 value)
{
    const ta_byte_box *box = ta_byte_array_at(state, value);
    return box ? (double)ta_count(box) : -1;
}

bool ta_typed_read(ta_tinyscript_executor *state, const ta_typed_slot *slot, ta_binary64 *value)
{
    const ta_byte_box *box = ta_byte_array_at(state, slot->array);
    double index = slot->index;
    *value = ta_pack_value(TA_VOID, 0);
    if (!box || !(index >= 0 && index < (double)ta_count(box))) return true;
    if (!ta_bigint_type(box->type)) {
        *value = ta_pack_value(TA_NUMBER, ta_element_number(ta_element_at(box, (size_t)index), box->type));
        return true;
    }
    if (!ta_push_element(state, box, (size_t)index)) return false;
    *value = ta_pop_slot(state);
    return true;
}

bool ta_typed_write(ta_tinyscript_executor *state, const ta_typed_slot *slot)
{
    ta_byte_box *box = ta_byte_array_at(state, slot->array);
    ta_record *record = box ? ta_writable_record(state, &box->ordinary) : NULL;
    if (!record) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_typedarray_store(state, record, &(ta_map_pair){.key = ta_index_key(slot->index), .value = slot->value.bits});
}

bool ta_typed_set_element(ta_tinyscript_executor *state, ta_native_arguments args)
{
    if (args.count < 3) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 key = args.values[1];
    double index = ta_tag_kind(key.bits) == TA_NUMBER ? key.number : 0.0 / 0.0;
    return ta_typed_write(state, &(ta_typed_slot){args.values[0], index, args.values[2]}) &&
        ta_push_slot(state, ta_pack_value(TA_BOOLEAN, 1));
}

ta_binary64 ta_typed_constructor(const ta_tinyscript_executor *state, ta_binary64 exemplar)
{
    const ta_byte_box *box = ta_byte_array_at(state, exemplar);
    return box ? ta_pack_value(TA_NATIVE, ta_element_constructors[box->type]) : ta_pack_value(TA_VOID, 0);
}

bool ta_typed_create(ta_tinyscript_executor *state, const ta_typed_shape *shape)
{
    return ta_new_typed(state, (ta_array_shape){shape->length, shape->type, ta_pack_value(TA_VOID, 0)}) != NULL;
}

bool ta_typed_species_result(ta_tinyscript_executor *state, const ta_typed_species *species)
{
    const ta_byte_box *made = ta_byte_array_at(state, species->made), *exemplar = ta_byte_array_at(state, species->exemplar);
    if (!made) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
    if (ta_out_of_bounds(made)) return ta_bounds_error(state, made);
    /* Every caller writes the result's elements. */
    if (made->immutable) return ta_immutable_error(state);
    if ((double)ta_count(made) < species->length)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "The species constructor made a typed array that is too short");
    if (exemplar && ta_bigint_type(made->type) != ta_bigint_type(exemplar->type))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot mix BigInt and other types, use explicit conversions");
    return true;
}

bool ta_typed_slice_range(ta_tinyscript_executor *state, const ta_typedarray_call *call, ta_typed_range *range)
{
    const ta_byte_box *box = ta_valid_bytes(state, call->receiver);
    if (!box) return false;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    size_t length = ta_count(box), start = 0, end = length;
    if (!ta_relative_argument(state, call->args.count ? call->args.values[0] : undefined, (ta_relative_index){length, &start}) ||
        !ta_relative_argument(state, call->args.count > 1 ? call->args.values[1] : undefined, (ta_relative_index){length, &end})) return false;
    range->start = (double)start;
    range->count = end > start ? (double)(end - start) : 0;
    return true;
}

bool ta_typed_default_species(ta_tinyscript_executor *state, ta_binary64 exemplar)
{
    const ta_byte_box *box = ta_byte_array_at(state, exemplar);
    if (!box) return false;
    ta_binary64 constructor = ta_pack_value(TA_NATIVE, ta_element_constructors[box->type]);
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), species = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){exemplar, &key}, &raw);
    if (raw != constructor.bits) return false;
    ta_binary64 holder = constructor;
    if (!ta_function_properties(state, &holder)) return false;
    raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){holder, &species}, &raw);
    ta_accessor_descriptor pair;
    return ta_tag_kind(raw) == TA_ACCESSOR && ta_accessor_pair(state, raw, &pair) &&
        pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_SPECIES).bits;
}

bool ta_typed_iterates(ta_tinyscript_executor *state, ta_binary64 source)
{
    /* A Proxy's iterator method and elements are its traps': all of it in taConstruct. */
    return ta_proxy_object(state, source) || (ta_object_type(ta_tag_kind(source.bits)) && !ta_byte_array_at(state, source) &&
        !ta_buffer_at(state, source) && ta_tag_kind(ta_iterator_method(state, source)) != TA_VOID);
}

bool ta_typed_from_list(ta_tinyscript_executor *state, const ta_typed_list *list)
{
    ta_byte_fill fill = {.source = list->values, .prototype = list->prototype, .type = list->type, .rest = list->rest};
    return ta_fill_from_array_like(state, &fill);
}

/* BYTES_PER_ELEMENT (23.2.6.1, 23.2.7.1) of the constructor's type, read-only and permanent. */
bool ta_bytes_per_element(ta_tinyscript_executor *state, ta_record *record, uint32_t native)
{
    ta_key key;
    if (!ta_ascii_value(state, ta_text("BYTES_PER_ELEMENT")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    key.read_only = key.permanent = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = key,
        .value = ta_pack_value(TA_NUMBER, (double)ta_element_size((uint8_t)ta_typedarray_type(native)))});
}

/* %TypedArray%.prototype: the constructor, the shared methods, getters, @@iterator, toString and @@toStringTag; its handle pushed. */
static bool ta_typedarray_base(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double base = ta_pop(state);
    ta_record *typed = ta_new_record_at(state, base);
    if (!ta_hidden_field(state, typed, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TYPEDARRAY)}))
        return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_TYPEDARRAY && !ta_base64_native(id) && !ta_hidden_field(state, typed, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    /* @@iterator is values, and toString is Array.prototype.toString, the same function objects
     * (23.2.3.37, 23.2.3.35). */
    if (!ta_hidden_field(state, typed, (ta_property_entry){.key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_TYPEDARRAY_VALUES)}) ||
        !ta_hidden_field(state, typed, (ta_property_entry){.key = ta_native_key(TA_NATIVE_PROTO_ARRAY_TOSTRING), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_ARRAY_TOSTRING)}))
        return false;
    static const struct { const char *name; uint32_t getter; } getters[] = {
        {"buffer", TA_NATIVE_GET_TYPEDARRAY_BUFFER}, {"byteLength", TA_NATIVE_GET_TYPEDARRAY_BYTELENGTH},
        {"byteOffset", TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET}, {"length", TA_NATIVE_GET_TYPEDARRAY_LENGTH},
    };
    for (size_t index = 0; index < sizeof getters / sizeof getters[0]; ++index) {
        ta_key key;
        ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, getters[index].getter), ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(getters[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor}) ||
            !ta_hidden_field(state, typed, (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
    }
    /* get [Symbol.toStringTag] (23.2.3.38): an accessor with no setter, keyed by the well-known symbol. */
    ta_accessor_descriptor tag = {ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG), ta_pack_value(TA_VOID, 0)};
    ta_key tag_key = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag_key.read_only = true;
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = tag}) ||
        !ta_hidden_field(state, typed, (ta_property_entry){.key = tag_key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))})) return false;
    return ta_push(state, base);
}

/* %TypedArray%.prototype (native is %TypedArray%), or a typed array constructor's prototype over it,
 * its handle pushed: every typed array shares %TypedArray%'s. */
bool ta_typedarray_prototype(ta_tinyscript_executor *state, uint32_t native)
{
    if (native == TA_NATIVE_GLOBAL_TYPEDARRAY) return ta_typedarray_base(state);
    ta_binary64 base;
    if (!ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_TYPEDARRAY), &base)) return false;
    if (!ta_new_record(state, ta_record_at(state, ta_unpack_scalar(base)), NULL)) return false;
    double handle = ta_pop(state);
    ta_record *prototype = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, native)}) ||
        !ta_bytes_per_element(state, ta_new_record_at(state, handle), native)) return false;
    if (native == TA_NATIVE_GLOBAL_UINT8ARRAY && !ta_base64_install(state, ta_new_record_at(state, handle), false)) return false;
    return ta_push(state, handle);
}

/* The DataView a value is, or NULL. */
static ta_data_view_box *ta_data_view_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_DATAVIEW ? (ta_data_view_box *)object->value.ordinary.record : NULL;
}

/* GetArrayBufferMaxByteLengthOption (25.1.3.7): -1 when options is no object or its maxByteLength
 * is undefined, else ToIndex of it. A getter runs as a restartable native's journaled read. */
static bool ta_max_length_option(ta_tinyscript_executor *state, ta_binary64 options, double *most)
{
    *most = -1;
    if (!ta_object_type(ta_tag_kind(options.bits))) return true;
    ta_key key;
    if (!ta_ascii_value(state, ta_text("maxByteLength")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    ta_binary64 value = ta_pack_value(TA_VOID, 0);
    ta_chain_lookup(state, (ta_key_query){options, &key}, &value.bits);
    if (ta_tag_kind(value.bits) == TA_ACCESSOR &&
        !ta_replay_getter(state, &(ta_getter_read){value.bits, options, "a maxByteLength option that is an accessor (a native calls no guest code)"}, &value))
        return false;
    return ta_tag_kind(value.bits) == TA_VOID || ta_index_of(state, value, most);
}

/* The length and maxByteLength of new ArrayBuffer and new SharedArrayBuffer (25.1.4.1, 25.2.3.1):
 * ToIndex of length, then the option, then a RangeError for a length past it; the object comes
 * from new.target's prototype (GetPrototypeFromConstructor) before its bytes, which past what the
 * engine can hold are a RangeError (CreateByteDataBlock). most is -1 for a fixed length. */
typedef struct { double length, most; ta_binary64 prototype; } ta_buffer_request;

static bool ta_buffer_arguments(ta_tinyscript_executor *state, const ta_typedarray_call *call, ta_buffer_request *request)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_index_of(state, call->args.count ? call->args.values[0] : undefined, &request->length) ||
        !ta_max_length_option(state, call->args.count > 1 ? call->args.values[1] : undefined, &request->most)) return false;
    if (request->most >= 0 && request->length > request->most)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array buffer max length");
    if (!ta_constructor_prototype(state, call->receiver, &request->prototype)) return false;
    if (request->length > ta_most_bytes || request->most > ta_most_bytes)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Array buffer allocation failed");
    return true;
}

/* new ArrayBuffer(length, options) (25.1.4.1): length zero bytes, resizable up to a maxByteLength
 * option that is not undefined. */
bool ta_arraybuffer_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_buffer_request request;
    if (!ta_buffer_arguments(state, call, &request)) return false;
    double length = request.length, most = request.most;
    ta_binary64 prototype = request.prototype;
    bool resizable = most >= 0;
    uint32_t store = 0;
    if (length > 0 && !ta_new_store(state, (size_t)length, &store)) return false;
    uint32_t made = ta_new_buffer(state, (ta_buffer_shape){store, (uint32_t)length, prototype});
    if (!made) return false;
    ta_buffer_box *buffer = ta_buffer_at(state, ta_pack_value(TA_RECORD, made));
    buffer->resizable = resizable;
    buffer->max_length = resizable ? (uint32_t)most : (uint32_t)length;
    return true;
}

/* ArrayBuffer.prototype.slice (25.1.6.7): a new ArrayBuffer with a copy of the bytes from start to end. */
static bool ta_buffer_slice(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = call->args;
    if (ta_buffer_at(state, call->receiver)->detached) return ta_detached_error(state);
    /* The length the relative indices resolve against is the one before the conversions (25.1.6.7
     * step 5); after them the buffer is checked again and only the bytes it still holds are copied. */
    double before = ta_buffer_at(state, call->receiver)->length;
    if (!ta_replay_snapshot(state, &before)) return false;
    size_t length = (size_t)before, start = 0, end = length;
    if (!ta_relative_argument(state, args.count ? args.values[0] : undefined, (ta_relative_index){length, &start}) ||
        !ta_relative_argument(state, args.count > 1 ? args.values[1] : undefined, (ta_relative_index){length, &end}) ||
        !ta_default_species(state, call->receiver, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAYBUFFER))) return false;
    size_t count = end > start ? end - start : 0;
    uint32_t store = 0;
    if (count && !ta_new_store(state, count, &store)) return false;
    const ta_buffer_box *source = ta_buffer_at(state, call->receiver);
    if (source->detached) return ta_detached_error(state);
    size_t copied = start >= source->length ? 0 : source->length - start;
    if (copied > count) copied = count;
    if (copied) {
        const uint8_t *from = ta_store_data(state, source->store) + start;
        ta_copy(ta_store_data(state, store), from, copied);
    }
    return ta_new_buffer(state, (ta_buffer_shape){store, (uint32_t)count, undefined}) != 0;
}

/* DetachArrayBuffer (25.1.3.5) of a store: every ArrayBuffer over it and every typed array viewing
 * it lose their bytes and are marked detached. The views of a store are not linked to it, so the
 * session's heap is walked: a detach is rare, and the element reads and writes keep their one
 * bounds check, which an empty view fails. A DataView reads its ArrayBuffer's mark. */
/* The ArrayBuffer a walk of the heap changes: its handle and its store (0 for none). A view of it
 * has the one or the other (one of an empty buffer has no store). */
typedef struct { uint32_t buffer, store; } ta_store_owner;

static bool ta_views_owner(const ta_byte_box *view, ta_store_owner owner)
{
    return (owner.store && view->store == owner.store) || (owner.buffer && view->buffer == owner.buffer);
}

static void ta_detach_store(ta_tinyscript_executor *state, ta_store_owner owner)
{
    uint32_t count = ta_hot_view(state)->object_count;
    for (uint32_t id = 1; id <= count; ++id) {
        ta_object *object = ta_handle_slot(state, id);
        if (object->kind != TA_OBJECT_RECORD) continue;
        if (object->value.ordinary.brand == TA_BRAND_UINT8ARRAY) {
            ta_byte_box *view = (ta_byte_box *)object->value.ordinary.record;
            if (!ta_views_owner(view, owner)) continue;
            view->bytes = (ta_bytes){NULL, 0};
            view->store = view->offset = 0;
            view->detached = true;
        } else if (object->value.ordinary.brand == TA_BRAND_ARRAYBUFFER) {
            ta_buffer_box *buffer = (ta_buffer_box *)object->value.ordinary.record;
            if (id != owner.buffer && (!owner.store || buffer->store != owner.store)) continue;
            buffer->store = buffer->length = 0;
            buffer->detached = true;
        }
    }
}

/* After a resize, every typed array viewing the buffer views its new store: a length-tracking one
 * the whole elements from its offset to the end, a fixed-length one its declared bytes, and either
 * none when it starts past the end, or the fixed one ends past it (IsTypedArrayOutOfBounds). */
static void ta_resize_views(ta_tinyscript_executor *state, uint32_t handle)
{
    const ta_buffer_box *buffer = ta_buffer_at(state, ta_pack_value(TA_RECORD, handle));
    size_t total = buffer->length;
    uint8_t *data = buffer->store ? ta_store_data(state, buffer->store) : NULL;
    uint32_t count = ta_hot_view(state)->object_count;
    for (uint32_t id = 1; id <= count; ++id) {
        ta_object *object = ta_handle_slot(state, id);
        if (object->kind != TA_OBJECT_RECORD || object->value.ordinary.brand != TA_BRAND_UINT8ARRAY) continue;
        ta_byte_box *view = (ta_byte_box *)object->value.ordinary.record;
        if (view->buffer != handle) continue;
        size_t size = ta_element_size(view->type), length = view->declared;
        view->store = buffer->store;
        view->out_of_bounds = view->offset > total || (!view->tracking && view->offset + length > total);
        if (view->tracking && !view->out_of_bounds) length = (total - view->offset) / size * size;
        view->bytes = view->out_of_bounds || !length ? (ta_bytes){NULL, 0} : (ta_bytes){data + view->offset, length};
    }
}

/* ArrayBuffer.prototype.resize (25.1.6.6): the new length by ToIndex, then a TypeError when the
 * buffer is detached and a RangeError past its maximum. The buffer gets a new store with the bytes
 * that fit, the rest zero, and its views are measured again. */
static bool ta_buffer_resize(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    if (!ta_buffer_at(state, call->receiver)->resizable)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Method ArrayBuffer.prototype.resize called on incompatible receiver: not resizable");
    double length;
    if (!ta_index_of(state, call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0), &length)) return false;
    const ta_buffer_box *source = ta_buffer_at(state, call->receiver);
    if (source->detached) return ta_detached_error(state);
    if (length > source->max_length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array buffer length");
    uint32_t store = 0, handle = (uint32_t)ta_unpack_scalar(call->receiver);
    if (length > 0 && !ta_new_store(state, (size_t)length, &store)) return false;
    ta_buffer_box *buffer = ta_buffer_at(state, call->receiver);
    size_t kept = buffer->length < (size_t)length ? buffer->length : (size_t)length;
    if (kept)
        ta_copy(ta_store_data(state, store),
            ta_store_data(state, buffer->store), kept);
    buffer->store = store;
    buffer->length = (uint32_t)length;
    ta_resize_views(state, handle);
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* ArrayBuffer.prototype.transfer and transferToFixedLength (25.1.6.8, 25.1.6.9; ArrayBufferCopyAndDetach,
 * 25.1.3.3): a new ArrayBuffer of the new length (the old one's when undefined) with the bytes that
 * fit, and the receiver detached. transfer keeps a resizable buffer's maximum, which the new length
 * may not pass. The new buffer gets a store of its own; the receiver's views keep none. */
static bool ta_buffer_transfer(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    double length = ta_buffer_at(state, call->receiver)->length;
    if (call->args.count && ta_tag_kind(call->args.values[0].bits) != TA_VOID && !ta_index_of(state, call->args.values[0], &length))
        return false;
    const ta_buffer_box *source = ta_buffer_at(state, call->receiver);
    if (source->detached) return ta_detached_error(state);
    if (source->immutable) return ta_immutable_error(state);
    bool resizable = source->resizable && call->id == TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFER;
    uint32_t most = source->max_length;
    if (resizable && length > most) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array buffer length");
    if (length > ta_most_bytes) return ta_language_error(state, TA_ERROR_RANGEERROR, "Array buffer allocation failed");
    size_t count = (size_t)length;
    uint32_t store = 0;
    if (count && !ta_new_store(state, count, &store)) return false;
    source = ta_buffer_at(state, call->receiver);
    size_t kept = source->length < count ? source->length : count;
    if (kept)
        ta_copy(ta_store_data(state, store),
            ta_store_data(state, source->store), kept);
    uint32_t old = source->store;
    uint32_t made = ta_new_buffer(state, (ta_buffer_shape){store, (uint32_t)count, ta_pack_value(TA_VOID, 0)});
    if (!made) return false;
    ta_buffer_box *buffer = ta_buffer_at(state, ta_pack_value(TA_RECORD, made));
    buffer->resizable = resizable;
    buffer->max_length = resizable ? most : (uint32_t)count;
    buffer->immutable = call->id == TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOIMMUTABLE;
    ta_detach_store(state, (ta_store_owner){(uint32_t)ta_unpack_scalar(call->receiver), old});
    return true;
}

/* ArrayBuffer.prototype.sliceToImmutable (the immutable ArrayBuffer proposal): a new immutable
 * ArrayBuffer with a copy of the bytes from start to end, resolved against the length before the
 * conversions; a TypeError when they detach the buffer, a RangeError when they shrink it below end. */
static bool ta_buffer_slice_immutable(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = call->args;
    if (ta_buffer_at(state, call->receiver)->detached) return ta_detached_error(state);
    double before = ta_buffer_at(state, call->receiver)->length;
    if (!ta_replay_snapshot(state, &before)) return false;
    size_t length = (size_t)before, start = 0, end = length;
    if (!ta_relative_argument(state, args.count ? args.values[0] : undefined, (ta_relative_index){length, &start}) ||
        !ta_relative_argument(state, args.count > 1 ? args.values[1] : undefined, (ta_relative_index){length, &end})) return false;
    const ta_buffer_box *source = ta_buffer_at(state, call->receiver);
    if (source->detached) return ta_detached_error(state);
    size_t count = end > start ? end - start : 0;
    if (count && end > source->length) return ta_language_error(state, TA_ERROR_RANGEERROR, "The ArrayBuffer is shorter than the end of the slice");
    uint32_t store = 0;
    if (count && !ta_new_store(state, count, &store)) return false;
    source = ta_buffer_at(state, call->receiver);
    if (count)
        ta_copy(ta_store_data(state, store),
            ta_store_data(state, source->store) + start, count);
    uint32_t made = ta_new_buffer(state, (ta_buffer_shape){store, (uint32_t)count, undefined});
    if (!made) return false;
    ta_buffer_at(state, ta_pack_value(TA_RECORD, made))->immutable = true;
    return true;
}

bool ta_arraybuffer_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    if (call->id == TA_NATIVE_GLOBAL_ARRAYBUFFER) return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor ArrayBuffer requires 'new'");
    if (call->id == TA_NATIVE_STATIC_ARRAYBUFFER_ISVIEW)
        return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, call->args.count && (ta_byte_array_at(state, call->args.values[0]) ||
            ta_data_view_at(state, call->args.values[0]))));
    const ta_buffer_box *buffer = ta_buffer_at(state, call->receiver);
    /* A SharedArrayBuffer has ArrayBuffer's brand but none of its methods (IsSharedArrayBuffer). */
    if (!buffer || buffer->shared) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not an ArrayBuffer");
    switch (call->id) {
        case TA_NATIVE_GET_ARRAYBUFFER_BYTELENGTH: return ta_push_slot(state, ta_pack_value(TA_NUMBER, buffer->length));
        case TA_NATIVE_GET_ARRAYBUFFER_MAXBYTELENGTH: /* 0 once detached. */
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, buffer->detached ? 0 : buffer->resizable ? buffer->max_length : buffer->length));
        case TA_NATIVE_GET_ARRAYBUFFER_RESIZABLE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, buffer->resizable));
        case TA_NATIVE_GET_ARRAYBUFFER_DETACHED: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, buffer->detached));
        case TA_NATIVE_GET_ARRAYBUFFER_IMMUTABLE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, buffer->immutable));
        case TA_NATIVE_PROTO_ARRAYBUFFER_SLICE: return ta_buffer_slice(state, call);
        case TA_NATIVE_PROTO_ARRAYBUFFER_SLICETOIMMUTABLE: return ta_buffer_slice_immutable(state, call);
        case TA_NATIVE_PROTO_ARRAYBUFFER_RESIZE: return ta_buffer_resize(state, call);
        case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFER: case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOFIXEDLENGTH:
        case TA_NATIVE_PROTO_ARRAYBUFFER_TRANSFERTOIMMUTABLE:
            return ta_buffer_transfer(state, call);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* ArrayBuffer.prototype (25.1.6) or SharedArrayBuffer.prototype (25.2.5), over Object.prototype: the
 * constructor, its owner's methods, the getters and @@toStringTag; its handle pushed. */
typedef struct { const char *name; uint32_t getter; } ta_buffer_getter;
typedef struct {
    uint32_t constructor;
    uint16_t owner;
    const char *tag;
    const ta_buffer_getter *getters;
    size_t getter_count;
} ta_buffer_kind;

static bool ta_buffer_prototype(ta_tinyscript_executor *state, const ta_buffer_kind *kind)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, kind->constructor)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == kind->owner &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    for (size_t index = 0; index < kind->getter_count; ++index) {
        ta_key key;
        ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, kind->getters[index].getter), ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(kind->getters[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor}) ||
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
            return false;
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text(kind->tag)) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

bool ta_arraybuffer_prototype(ta_tinyscript_executor *state)
{
    static const ta_buffer_getter getters[] = {
        {"byteLength", TA_NATIVE_GET_ARRAYBUFFER_BYTELENGTH}, {"maxByteLength", TA_NATIVE_GET_ARRAYBUFFER_MAXBYTELENGTH},
        {"resizable", TA_NATIVE_GET_ARRAYBUFFER_RESIZABLE}, {"detached", TA_NATIVE_GET_ARRAYBUFFER_DETACHED},
        {"immutable", TA_NATIVE_GET_ARRAYBUFFER_IMMUTABLE},
    };
    return ta_buffer_prototype(state, &(ta_buffer_kind){TA_NATIVE_GLOBAL_ARRAYBUFFER, TA_ARRAYBUFFER, "ArrayBuffer",
        getters, sizeof getters / sizeof getters[0]});
}

bool ta_sharedarraybuffer_prototype(ta_tinyscript_executor *state)
{
    static const ta_buffer_getter getters[] = {
        {"byteLength", TA_NATIVE_GET_SHAREDARRAYBUFFER_BYTELENGTH}, {"maxByteLength", TA_NATIVE_GET_SHAREDARRAYBUFFER_MAXBYTELENGTH},
        {"growable", TA_NATIVE_GET_SHAREDARRAYBUFFER_GROWABLE},
    };
    return ta_buffer_prototype(state, &(ta_buffer_kind){TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER, TA_SHAREDARRAYBUFFER, "SharedArrayBuffer",
        getters, sizeof getters / sizeof getters[0]});
}

/* A new SharedArrayBuffer over a shared store (a TA_OBJECT_SHARED handle), its length and maximum the
 * block's, with SharedArrayBuffer.prototype, pushed. Two SharedArrayBuffers of one session may hold
 * one store: the store's handle holds the block. */
static bool ta_shared_buffer_over(ta_tinyscript_executor *state, uint32_t store, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER), &prototype)) return false;
    const ta_tinyscript_shared_block *block = ta_shared_store(state, store);
    uint32_t made = ta_new_buffer(state, (ta_buffer_shape){store, (uint32_t)ta_shared_length(block), prototype});
    if (!made) return false;
    ta_buffer_box *buffer = (ta_buffer_box *)ta_record_at(state, made);
    buffer->shared = true;
    buffer->resizable = block->growable != 0;
    buffer->max_length = (uint32_t)block->max_length;
    return true;
}

bool ta_sharedarraybuffer_share(ta_tinyscript_executor *state, ta_binary64 source)
{
    return ta_shared_buffer_over(state, ta_buffer_at(state, source)->store, ta_pack_value(TA_VOID, 0));
}

bool ta_shared_buffer_open(ta_tinyscript_executor *state, uint64_t id)
{
    uint32_t store;
    return ta_open_shared(state, id, &store) && ta_shared_buffer_over(state, store, ta_pack_value(TA_VOID, 0));
}

const ta_tinyscript_shared_block *ta_shared_buffer_of(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    const ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    if (!object || object->value.ordinary.brand != TA_BRAND_ARRAYBUFFER) return NULL;
    const ta_buffer_box *buffer = (const ta_buffer_box *)object->value.ordinary.record;
    return buffer->shared ? ta_shared_store(state, buffer->store) : NULL;
}

/* new SharedArrayBuffer(length, options) (25.2.3.1): length zero bytes in a new block of the host's,
 * growable up to a maxByteLength option that is not undefined. */
bool ta_sharedarraybuffer_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_buffer_request request;
    if (!ta_buffer_arguments(state, call, &request)) return false;
    bool growable = request.most >= 0;
    size_t length = (size_t)request.length;
    uint32_t store;
    if (!ta_new_shared_block(state, &(ta_tinyscript_shared_request){length, growable ? (size_t)request.most : length, growable}, &store))
        return false;
    return ta_shared_buffer_over(state, store, request.prototype);
}

/* SharedArrayBuffer.prototype.grow (25.2.5.3): the block's length raised in place, never lowered. */
static bool ta_shared_grow_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    if (!ta_buffer_at(state, call->receiver)->resizable)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Method SharedArrayBuffer.prototype.grow called on incompatible receiver: not growable");
    double length;
    if (!ta_index_of(state, call->args.count ? call->args.values[0] : ta_pack_value(TA_VOID, 0), &length)) return false;
    const ta_buffer_box *buffer = ta_buffer_at(state, call->receiver);
    if (length > buffer->max_length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid length parameter");
    if (!ta_shared_grow(ta_shared_store(state, buffer->store), (size_t)length))
        return ta_language_error(state, TA_ERROR_RANGEERROR, "SharedArrayBuffer.prototype.grow: Invalid length parameter");
    ta_resize_views(state, (uint32_t)ta_unpack_scalar(call->receiver));
    return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

/* SharedArrayBuffer.prototype.slice (25.2.5.6): a new SharedArrayBuffer in a new block with a copy of
 * the bytes from start to end. */
static bool ta_shared_slice(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = call->args;
    double before = ta_buffer_at(state, call->receiver)->length;
    if (!ta_replay_snapshot(state, &before)) return false;
    size_t length = (size_t)before, start = 0, end = length;
    if (!ta_relative_argument(state, args.count ? args.values[0] : undefined, (ta_relative_index){length, &start}) ||
        !ta_relative_argument(state, args.count > 1 ? args.values[1] : undefined, (ta_relative_index){length, &end}) ||
        !ta_default_species(state, call->receiver, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER))) return false;
    size_t count = end > start ? end - start : 0;
    uint32_t store;
    if (!ta_new_shared_block(state, &(ta_tinyscript_shared_request){count, count, 0}, &store)) return false;
    const ta_buffer_box *source = ta_buffer_at(state, call->receiver);
    size_t copied = start >= source->length ? 0 : source->length - start;
    if (copied > count) copied = count;
    if (copied) ta_copy(ta_store_data(state, store), ta_store_data(state, source->store) + start, copied);
    return ta_shared_buffer_over(state, store, undefined);
}

bool ta_sharedarraybuffer_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    if (call->id == TA_NATIVE_GLOBAL_SHAREDARRAYBUFFER)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor SharedArrayBuffer requires 'new'");
    const ta_buffer_box *buffer = ta_buffer_at(state, call->receiver);
    if (!buffer || !buffer->shared) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a SharedArrayBuffer");
    switch (call->id) {
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_BYTELENGTH: return ta_push_slot(state, ta_pack_value(TA_NUMBER, buffer->length));
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_MAXBYTELENGTH:
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, buffer->resizable ? buffer->max_length : buffer->length));
        case TA_NATIVE_GET_SHAREDARRAYBUFFER_GROWABLE: return ta_push_slot(state, ta_pack_value(TA_BOOLEAN, buffer->resizable));
        case TA_NATIVE_PROTO_SHAREDARRAYBUFFER_GROW: return ta_shared_grow_method(state, call);
        case TA_NATIVE_PROTO_SHAREDARRAYBUFFER_SLICE: return ta_shared_slice(state, call);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
}

/* new DataView(buffer, byteOffset, byteLength) (25.3.2.1): a view of the buffer from the offset, to
 * its end when no length is given. The prototype is read from the new target after the checks. */
bool ta_dataview_construct(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = call->args;
    ta_binary64 buffer = args.count ? args.values[0] : undefined;
    if (!ta_buffer_at(state, buffer)) return ta_language_error(state, TA_ERROR_TYPEERROR, "First argument to DataView constructor must be an ArrayBuffer");
    double offset, length = 0;
    if (!ta_index_of(state, args.count > 1 ? args.values[1] : undefined, &offset)) return false;
    /* The buffer's length as read before byteLength's conversion, -1 when detached: a retry after
     * that conversion detached or resized it reads it as the first attempt did (steps 4 and 5). */
    double size = ta_buffer_at(state, buffer)->detached ? -1 : (double)ta_buffer_at(state, buffer)->length;
    if (!ta_replay_snapshot(state, &size)) return false;
    if (size < 0) return ta_detached_error(state);
    if (offset > size) return ta_language_error(state, TA_ERROR_RANGEERROR, "Start offset is outside the bounds of the buffer");
    bool rest = args.count < 3 || ta_tag_kind(args.values[2].bits) == TA_VOID;
    bool tracking = rest && ta_buffer_at(state, buffer)->resizable;
    if (rest) length = size - offset;
    else {
        if (!ta_index_of(state, args.values[2], &length)) return false;
        if (offset + length > size) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid DataView length");
    }
    ta_binary64 prototype = undefined;
    if (!ta_constructor_prototype(state, call->receiver, &prototype)) return false;
    ta_replay_close(state);
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATAVIEW), &prototype)) return false;
    /* The conversions and the prototype's getter may have detached or shrunk the buffer (steps 11 to 14). */
    const ta_buffer_box *now = ta_buffer_at(state, buffer);
    if (now->detached) return ta_detached_error(state);
    if (offset > now->length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Start offset is outside the bounds of the buffer");
    if (!rest && offset + length > now->length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid DataView length");
    ta_data_view_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_data_view_box));
    if (!box) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    *box = (ta_data_view_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_NONE},
        .buffer = (uint32_t)ta_unpack_scalar(buffer), .offset = (uint32_t)offset, .length = (uint32_t)length, .tracking = tracking};
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_DATAVIEW}})) return false;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state)));
}

/* Each get and set method's element type, and whether it stores. */
static int ta_view_access(uint32_t id, bool *store)
{
    static const struct { uint16_t id; int8_t type; } access[] = {
        {TA_NATIVE_PROTO_DATAVIEW_GETINT8, TA_ELEMENT_INT8}, {TA_NATIVE_PROTO_DATAVIEW_GETUINT8, TA_ELEMENT_UINT8},
        {TA_NATIVE_PROTO_DATAVIEW_GETINT16, TA_ELEMENT_INT16}, {TA_NATIVE_PROTO_DATAVIEW_GETUINT16, TA_ELEMENT_UINT16},
        {TA_NATIVE_PROTO_DATAVIEW_GETINT32, TA_ELEMENT_INT32}, {TA_NATIVE_PROTO_DATAVIEW_GETUINT32, TA_ELEMENT_UINT32},
        {TA_NATIVE_PROTO_DATAVIEW_GETFLOAT32, TA_ELEMENT_FLOAT32}, {TA_NATIVE_PROTO_DATAVIEW_GETFLOAT64, TA_ELEMENT_FLOAT64},
        {TA_NATIVE_PROTO_DATAVIEW_GETFLOAT16, TA_ELEMENT_FLOAT16}, {TA_NATIVE_PROTO_DATAVIEW_SETFLOAT16, TA_ELEMENT_FLOAT16},
        {TA_NATIVE_PROTO_DATAVIEW_SETINT8, TA_ELEMENT_INT8}, {TA_NATIVE_PROTO_DATAVIEW_SETUINT8, TA_ELEMENT_UINT8},
        {TA_NATIVE_PROTO_DATAVIEW_SETINT16, TA_ELEMENT_INT16}, {TA_NATIVE_PROTO_DATAVIEW_SETUINT16, TA_ELEMENT_UINT16},
        {TA_NATIVE_PROTO_DATAVIEW_SETINT32, TA_ELEMENT_INT32}, {TA_NATIVE_PROTO_DATAVIEW_SETUINT32, TA_ELEMENT_UINT32},
        {TA_NATIVE_PROTO_DATAVIEW_SETFLOAT32, TA_ELEMENT_FLOAT32}, {TA_NATIVE_PROTO_DATAVIEW_SETFLOAT64, TA_ELEMENT_FLOAT64},
        {TA_NATIVE_PROTO_DATAVIEW_GETBIGINT64, TA_ELEMENT_BIGINT64}, {TA_NATIVE_PROTO_DATAVIEW_GETBIGUINT64, TA_ELEMENT_BIGUINT64},
        {TA_NATIVE_PROTO_DATAVIEW_SETBIGINT64, TA_ELEMENT_BIGINT64}, {TA_NATIVE_PROTO_DATAVIEW_SETBIGUINT64, TA_ELEMENT_BIGUINT64},
    };
    *store = id >= TA_NATIVE_PROTO_DATAVIEW_SETINT8;
    for (size_t index = 0; index < sizeof access / sizeof access[0]; ++index)
        if (access[index].id == id) return access[index].type;
    return -1;
}

/* ToBoolean of a value. */
static bool ta_truth_of(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* IsViewOutOfBounds and GetViewByteLength (25.3.1.3, 25.3.1.2): whether a DataView is out of
 * bounds, its ArrayBuffer detached or resized to end before it; its byte length when it is not, to
 * the buffer's end for a tracking view. */
static bool ta_view_detached(const ta_tinyscript_executor *state, const ta_data_view_box *view, size_t *length)
{
    const ta_buffer_box *buffer = (const ta_buffer_box *)ta_record_at(state, view->buffer);
    if (buffer->detached || view->offset > buffer->length || (!view->tracking && view->offset + view->length > buffer->length)) return true;
    *length = view->tracking ? buffer->length - view->offset : view->length;
    return false;
}

/* GetViewValue and SetViewValue (25.3.1.5, 25.3.1.6): the index by ToIndex, the value by ToNumber,
 * the byte order by ToBoolean, then the bounds; the bytes in the order asked. */
static bool ta_view_value(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    bool store;
    int type = ta_view_access(call->id, &store);
    if (type < 0) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_native_arguments args = call->args;
    double index, number = 0;
    uint64_t bits = 0;
    bool little, big = type == TA_ELEMENT_BIGINT64 || type == TA_ELEMENT_BIGUINT64;
    /* SetViewValue checks the buffer can be written before it reads an argument. */
    if (store && ((const ta_buffer_box *)ta_record_at(state, ta_data_view_at(state, call->receiver)->buffer))->immutable)
        return ta_immutable_error(state);
    if (!ta_index_of(state, args.count ? args.values[0] : undefined, &index)) return false;
    ta_binary64 value = args.count > 1 ? args.values[1] : undefined;
    if (store && !(big ? ta_bigint_bits_of(state, value, &bits) : ta_number_of(state, value, &number))) return false;
    unsigned order = store ? 2 : 1;
    if (!ta_truth_of(state, args.count > order ? args.values[order] : undefined, &little)) return false;
    const ta_data_view_box *view = ta_data_view_at(state, call->receiver);
    size_t length;
    if (ta_view_detached(state, view, &length)) return ta_detached_error(state);
    size_t size = ta_element_size((uint8_t)type);
    if (index + (double)size > (double)length) return ta_language_error(state, TA_ERROR_RANGEERROR, "Offset is outside the bounds of the DataView");
    const ta_buffer_box *buffer = (const ta_buffer_box *)ta_record_at(state, view->buffer); /* Its store is not 0: the view has bytes. */
    uint8_t *at = (uint8_t *)(uintptr_t)ta_store_data(state, buffer->store) +
        view->offset + (size_t)index;
    uint8_t element[8];
    if (store) {
        if (big) for (size_t byte = 0; byte < 8; ++byte) element[byte] = (uint8_t)(bits >> (8 * byte));
        else ta_element_store(element, (uint8_t)type, number);
        for (size_t byte = 0; byte < size; ++byte) at[byte] = element[little ? byte : size - 1 - byte];
        return ta_push_slot(state, undefined);
    }
    for (size_t byte = 0; byte < size; ++byte) element[byte] = at[little ? byte : size - 1 - byte];
    if (big) return ta_push_bigint_bits(state, ta_element_bits(element, 8), (uint8_t)type);
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_element_number(element, (uint8_t)type)));
}

bool ta_dataview_method(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    if (call->id == TA_NATIVE_GLOBAL_DATAVIEW) return ta_language_error(state, TA_ERROR_TYPEERROR, "Constructor DataView requires 'new'");
    const ta_data_view_box *view = ta_data_view_at(state, call->receiver);
    if (!view) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a DataView");
    switch (call->id) {
        case TA_NATIVE_GET_DATAVIEW_BUFFER: return ta_push_slot(state, ta_pack_value(TA_RECORD, view->buffer));
        case TA_NATIVE_GET_DATAVIEW_BYTELENGTH: case TA_NATIVE_GET_DATAVIEW_BYTEOFFSET: { /* 0 when out of bounds (IsViewOutOfBounds). */
            size_t length;
            if (ta_view_detached(state, view, &length)) return ta_push_slot(state, ta_pack_value(TA_NUMBER, 0));
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, call->id == TA_NATIVE_GET_DATAVIEW_BYTELENGTH ? (double)length : view->offset));
        }
        default: return ta_view_value(state, call);
    }
}

/* DataView.prototype (25.3.4), over Object.prototype: the constructor, the methods, the getters and
 * @@toStringTag; its handle pushed. */
bool ta_dataview_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double handle = ta_pop(state);
    if (!ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR),
            .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_DATAVIEW)})) return false;
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_method_at(id)->owner == TA_DATAVIEW &&
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
            return false;
    static const struct { const char *name; uint32_t getter; } getters[] = {
        {"buffer", TA_NATIVE_GET_DATAVIEW_BUFFER}, {"byteLength", TA_NATIVE_GET_DATAVIEW_BYTELENGTH},
        {"byteOffset", TA_NATIVE_GET_DATAVIEW_BYTEOFFSET},
    };
    for (size_t index = 0; index < sizeof getters / sizeof getters[0]; ++index) {
        ta_key key;
        ta_accessor_descriptor accessor = {ta_pack_value(TA_NATIVE, getters[index].getter), ta_pack_value(TA_VOID, 0)};
        if (!ta_ascii_value(state, ta_text(getters[index].name)) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
        key.read_only = true;
        if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_ACCESSOR, .value.accessor = accessor}) ||
            !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = key, .value = ta_pack_value(TA_ACCESSOR, ta_pop(state))}))
            return false;
    }
    ta_key tag = ta_protocol_key(TA_WELL_KNOWN_TOSTRINGTAG);
    tag.read_only = true;
    if (!ta_ascii_value(state, ta_text("DataView")) ||
        !ta_hidden_field(state, ta_new_record_at(state, handle), (ta_property_entry){.key = tag, .value = ta_pop_slot(state)})) return false;
    return ta_push(state, handle);
}

/* ta_typed_create(length, type, prototype) (builtins/typed-array.ts, taConstruct): a new typed array
 * of the type (TA_ELEMENT_*) with length zero elements and the prototype, its type's own when it is
 * not an object; a RangeError for a length out of range. */
bool ta_typed_create_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 prototype = ta_pop_slot(state), type = ta_pop_slot(state), length = ta_pop_slot(state);
    if (ta_tag_kind(type.bits) != TA_NUMBER || ta_tag_kind(length.bits) != TA_NUMBER || type.number < 0 ||
        type.number >= (double)TA_ELEMENT_COUNT) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_new_typed(state, (ta_array_shape){length.number, (uint8_t)type.number, prototype}) != NULL;
}

/* ta_typed_check(made, exemplar, count) (builtins/typed-array.ts): a constructor's result checked as
 * TypedArrayCreateFromConstructor and TypedArraySpeciesCreate check it (a typed array in bounds, of
 * at least count elements, of the exemplar's content type unless it is undefined). made pushed. */
bool ta_typed_check_intrinsic(ta_tinyscript_executor *state)
{
    ta_binary64 count = ta_pop_slot(state), exemplar = ta_pop_slot(state), made = ta_pop_slot(state);
    if (!ta_typed_species_result(state, &(ta_typed_species){made, exemplar, count.number})) return false;
    return ta_push_slot(state, made);
}

/* ta_typed_copy(receiver, made, start, count) (builtins/typed-array.ts, taSlice): slice's copy
 * (23.2.3.27 step 14) once its species made the result: the receiver checked again, then its
 * elements from start that it still holds read and set one by one. made pushed. */
bool ta_typed_copy_intrinsic(ta_tinyscript_executor *state)
{
    double count = ta_pop_slot(state).number, start = ta_pop_slot(state).number;
    ta_binary64 made = ta_pop_slot(state), receiver = ta_pop_slot(state);
    if (count > 0 && ta_detached_view(state, receiver)) return ta_detached_error(state);
    double end = start + count, length = ta_typed_length(state, receiver);
    if (end > length) end = length;
    const ta_byte_box *source = ta_byte_array_at(state, receiver);
    const ta_byte_box *target = ta_byte_array_at(state, made);
    if (source && target && source->type == target->type && end > start) {
        /* The same type: the bytes copied one by one from the first, as the specification's loop
         * does even over a shared buffer, a NaN's payload with them (23.2.3.27 step 14.b). */
        size_t size = ta_element_size(source->type);
        uint8_t *to = ta_element_at(target, 0);
        const uint8_t *from = source->bytes.data + (size_t)start * size;
        size_t bytes = (size_t)(end - start) * size;
        for (size_t index = 0; index < bytes; ++index) to[index] = from[index];
        return ta_push_slot(state, made);
    }
    for (double index = start; index < end; ++index) {
        ta_binary64 value;
        if (!ta_typed_read(state, &(ta_typed_slot){.array = receiver, .index = index}, &value) ||
            !ta_typed_write(state, &(ta_typed_slot){made, index - start, value})) return false;
    }
    return ta_push_slot(state, made);
}
