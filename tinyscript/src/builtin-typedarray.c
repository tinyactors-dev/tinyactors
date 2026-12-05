/* Built-in Uint8Array over %TypedArray%: byte stores, the constructor, %TypedArray%.prototype's
 * methods and getters, and %TypedArray%.from and of (ECMA-262 23.2). There is no ArrayBuffer: a
 * Uint8Array's bytes are a store only Uint8Arrays reach, which subarray's views share. */
#include "builtin.h"

/* The most bytes a store holds: past it, the allocation AllocateArrayBuffer makes fails (25.1.3.1). */
static const double ta_most_bytes = 1073741824.0;
enum { TA_JOIN_BATCH = 64 }; /* Parts a join gathers on the stack before it collapses them. */

/* The Uint8Array a value is, or NULL. */
ta_byte_box *ta_byte_array_at(const ta_tinyscript_executor *state, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_RECORD) return NULL;
    ta_object *object = ta_object_at(state, ta_unpack_scalar(value), TA_OBJECT_RECORD);
    return object && object->value.ordinary.brand == TA_BRAND_UINT8ARRAY ? (ta_byte_box *)object->value.ordinary.record : NULL;
}

/* ValidateTypedArray (23.2.4.4): the receiver as a Uint8Array, or a TypeError. */
static ta_byte_box *ta_valid_bytes(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    ta_byte_box *box = ta_byte_array_at(state, receiver);
    if (!box) ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
    return box;
}

/* ToNumber, a guest conversion refused by the conversion itself. */
static bool ta_number_of(ta_tinyscript_executor *state, ta_binary64 value, double *number)
{
    if (ta_tag_kind(value.bits) == TA_NUMBER) {
        *number = value.number;
        return true;
    }
    if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    *number = ta_pop(state);
    return true;
}

/* ToIntegerOrInfinity (7.1.5). */
static bool ta_integer_of(ta_tinyscript_executor *state, ta_binary64 value, double *integer)
{
    double number;
    if (!ta_number_of(state, value, &number)) return false;
    *integer = number != number ? 0 : ta_round_integral(TA_OP_F64_TRUNC, number) + 0.0;
    return true;
}

/* ToUint8 (7.1.11) of a Number. */
static uint8_t ta_uint8(double number)
{
    if (number != number || number - number != 0) return 0;
    double integer = ta_round_integral(TA_OP_F64_TRUNC, number);
    double modulo = integer - ta_round_integral(TA_OP_F64_FLOOR, integer / 256) * 256;
    return (uint8_t)modulo;
}

static bool ta_byte_of(ta_tinyscript_executor *state, ta_binary64 value, uint8_t *byte)
{
    double number;
    if (!ta_number_of(state, value, &number)) return false;
    *byte = ta_uint8(number);
    return true;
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
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_STRING, .value.string = {storage, length}})) return false;
    *store = (uint32_t)-ta_pop(state); /* A store is a string object: its handle is pushed negated. */
    return true;
}

/* What a new Uint8Array views: a stretch of a store, or, for no store, length new zero bytes. */
typedef struct { size_t length; uint32_t store, offset; } ta_byte_view;

/* A new Uint8Array of the view, with the prototype (Uint8Array.prototype when it is not an object),
 * pushed; its record, or NULL when it failed. */
static ta_byte_box *ta_new_bytes(ta_tinyscript_executor *state, ta_byte_view view, ta_binary64 prototype)
{
    if (!ta_object_type(ta_tag_kind(prototype.bits)) &&
        !ta_constructor_prototype(state, ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY), &prototype)) return NULL;
    if (!view.store && view.length && !ta_new_store(state, view.length, &view.store)) return NULL;
    ta_byte_box *box = ta_allocate(ta_heap_arena(state), sizeof *box, _Alignof(ta_byte_box));
    if (!box) {
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        return NULL;
    }
    *box = (ta_byte_box){.ordinary = {.prototype = prototype, .indices = TA_INDICES_BYTES}, .store = view.store, .offset = view.offset};
    if (view.length) {
        const ta_object *store = ta_handle_slot(state, view.store);
        box->bytes = (ta_bytes){store->value.string.storage->data + view.offset, view.length};
    }
    if (!ta_store_object(state, (ta_object){.kind = TA_OBJECT_RECORD,
            .value.ordinary = {.record = &box->ordinary, .brand = TA_BRAND_UINT8ARRAY}})) return NULL;
    return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) ? box : NULL;
}

/* A new Uint8Array of length zero bytes with the prototype, pushed; its record, or NULL when it failed. */
ta_byte_box *ta_new_byte_array(ta_tinyscript_executor *state, double length, ta_binary64 prototype)
{
    if (!(length >= 0 && length <= 9007199254740991.0)) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array length");
        return NULL;
    }
    if (length > ta_most_bytes) {
        ta_language_error(state, TA_ERROR_RANGEERROR, "Array buffer allocation failed");
        return NULL;
    }
    return ta_new_bytes(state, (ta_byte_view){.length = (size_t)length}, prototype);
}

/* A new Uint8Array holding a copy of the bytes, pushed. */
static bool ta_new_copy(ta_tinyscript_executor *state, ta_bytes bytes)
{
    ta_byte_box *copy = ta_new_byte_array(state, (double)bytes.length, ta_pack_value(TA_VOID, 0));
    if (!copy) return false;
    if (bytes.length) ta_copy((void *)(uintptr_t)copy->bytes.data, bytes.data, bytes.length);
    return true;
}

/* The elements of an array-like object stored as bytes into a new Uint8Array (23.2.5.1.5), or into
 * an existing one from an offset (set, 23.2.3.26.2). */
typedef struct { ta_binary64 source, prototype; ta_byte_box *target; size_t offset; } ta_byte_fill;

static bool ta_fill_from_array_like(ta_tinyscript_executor *state, ta_byte_fill *fill)
{
    uint64_t length;
    if (!ta_array_like_length(state, fill->source, &length)) return false;
    if (!fill->target) {
        fill->target = ta_new_byte_array(state, (double)length, fill->prototype);
        if (!fill->target) return false;
    } else if ((double)length + (double)fill->offset > (double)fill->target->bytes.length)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
    for (uint64_t index = 0; index < length; ++index) {
        ta_binary64 element;
        uint8_t byte;
        if (!ta_array_like_index(state, (ta_index_read){.receiver = fill->source, .index = index}, &element.bits)) return false;
        if (ta_tag_kind(element.bits) == TA_ACCESSOR) return ta_unsupported(state, "a typed array made from an object whose element is an accessor");
        if (!ta_byte_of(state, element, &byte)) return false;
        /* A conversion runs no guest code, so the target keeps its bytes and its length. */
        ((uint8_t *)(uintptr_t)fill->target->bytes.data)[fill->offset + index] = byte;
    }
    return true;
}

/* Whether an object is iterable by an @@iterator of its own or its chain: not an array, whose values
 * the array-like path reads as its iterator would, and not a Uint8Array. */
static bool ta_other_iterable(ta_tinyscript_executor *state, ta_binary64 object)
{
    uint8_t kind = ta_tag_kind(object.bits);
    if (kind == TA_ARRAY) return false;
    if (kind != TA_RECORD) return kind == TA_MAP || kind == TA_SET || kind == TA_ITERATOR;
    ta_key key = ta_protocol_key(TA_WELL_KNOWN_ITERATOR);
    uint64_t method = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){object, &key}, &method);
    uint8_t method_kind = ta_tag_kind(method);
    return method_kind != TA_VOID && method_kind != TA_NULL;
}

/* The bytes of an object for a new Uint8Array with the prototype, pushed (23.2.5.1.2 to 23.2.5.1.5). */
static bool ta_bytes_from_object(ta_tinyscript_executor *state, ta_binary64 object, ta_binary64 prototype)
{
    const ta_byte_box *source = ta_byte_array_at(state, object);
    if (source) {
        ta_byte_box *made = ta_new_byte_array(state, (double)source->bytes.length, prototype);
        if (!made) return false;
        if (source->bytes.length) ta_copy((void *)(uintptr_t)made->bytes.data, source->bytes.data, source->bytes.length);
        return true;
    }
    if (ta_other_iterable(state, object))
        return ta_unsupported(state, "a typed array made from an iterable other than an Array or a typed array");
    ta_byte_fill fill = {.source = object, .prototype = prototype};
    uint32_t depth = ta_stack_depth(state);
    if (!ta_fill_from_array_like(state, &fill)) return false;
    return ta_stack_depth(state) == depth + 1 || ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

bool ta_typedarray_construct(ta_tinyscript_executor *state, ta_binary64 new_target, ta_native_arguments args)
{
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0), prototype = ta_pack_value(TA_VOID, 0);
    if (new_target.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY).bits &&
        !ta_constructor_prototype(state, new_target, &prototype)) return false;
    if (ta_object_type(ta_tag_kind(first.bits))) return ta_bytes_from_object(state, first, prototype);
    double length = 0; /* ToIndex (7.1.22). */
    if (ta_tag_kind(first.bits) != TA_VOID && !ta_integer_of(state, first, &length)) return false;
    return ta_new_byte_array(state, length, prototype) != NULL;
}

/* %TypedArray%.from and of (23.2.2.1, 23.2.2.2): this must be Uint8Array, the one constructor. */
static bool ta_typedarray_static(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    if (receiver.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY).bits)
        return ta_callable(receiver) ? ta_unsupported(state, "a typed array method's static from a constructor other than Uint8Array")
                                     : ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a constructor");
    if (call->id == TA_NATIVE_STATIC_TYPEDARRAY_OF) {
        ta_byte_box *made = ta_new_byte_array(state, args.count, ta_pack_value(TA_VOID, 0));
        if (!made) return false;
        for (uint32_t index = 0; index < args.count; ++index)
            if (!ta_byte_of(state, args.values[index], (uint8_t *)(uintptr_t)made->bytes.data + index)) return false;
        return true;
    }
    ta_binary64 source = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    if (args.count > 1 && ta_tag_kind(args.values[1].bits) != TA_VOID)
        return ta_callable(args.values[1]) ? ta_unsupported(state, "Uint8Array.from with a mapping function (a native calls no guest code)")
                                           : ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Uint8Array.from requires an array-like or iterable");
    if (kind == TA_STRING) return ta_unsupported(state, "Uint8Array.from of a string, an iterable");
    if (!ta_object_type(kind)) return ta_new_byte_array(state, 0, ta_pack_value(TA_VOID, 0)) != NULL; /* No length: empty. */
    return ta_bytes_from_object(state, source, ta_pack_value(TA_VOID, 0));
}

/* The bytes joined by the separator text (a raw reference), pushed (23.2.3.18). */
static bool ta_join_bytes(ta_tinyscript_executor *state, ta_bytes bytes, double separator)
{
    uint32_t first = ta_stack_depth(state);
    for (size_t index = 0; index < bytes.length; ++index) {
        if (index && !ta_push(state, separator)) return false;
        if (!ta_value_string(state, ta_pack_value(TA_NUMBER, bytes.data[index]))) return false;
        if (ta_stack_depth(state) - first >= TA_JOIN_BATCH) {
            if (!ta_join_text_parts(state, first)) return false;
            ta_binary64 joined = ta_pop_slot(state);
            if (!ta_push(state, ta_unpack_scalar(joined))) return false;
        }
    }
    return ta_join_text_parts(state, first);
}

bool ta_typedarray_text(ta_tinyscript_executor *state, const ta_record *record)
{
    return ta_join_bytes(state, ((const ta_byte_box *)record)->bytes, (double)INT32_MIN + 1 + ',');
}

/* An element search: includes, indexOf and lastIndexOf (23.2.3.16, 23.2.3.17, 23.2.3.20). */
static bool ta_search_bytes(ta_tinyscript_executor *state, const ta_typedarray_call *call, ta_bytes bytes)
{
    uint32_t id = call->id;
    ta_native_arguments args = call->args;
    bool includes = id == TA_NATIVE_PROTO_TYPEDARRAY_INCLUDES, last = id == TA_NATIVE_PROTO_TYPEDARRAY_LASTINDEXOF;
    ta_binary64 missing = includes ? ta_pack_value(TA_BOOLEAN, 0) : ta_pack_value(TA_NUMBER, -1);
    if (!bytes.length) return ta_push_slot(state, missing);
    double start = last ? (double)bytes.length - 1 : 0;
    if (args.count > 1) { /* A fromIndex given, undefined too, is converted (0 for undefined). */
        if (!ta_integer_of(state, args.values[1], &start)) return false;
        if (last) start = start < 0 ? (double)bytes.length + start : (start > (double)bytes.length - 1 ? (double)bytes.length - 1 : start);
        else if (start < 0) start = (double)bytes.length + start < 0 ? 0 : (double)bytes.length + start;
    }
    ta_binary64 search = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    double wanted = search.number;
    /* SameValueZero and strict equality agree on bytes: only a Number from 0 to 255 is found. */
    if (ta_tag_kind(search.bits) == TA_NUMBER && wanted >= 0 && wanted <= 255 && wanted == (double)(uint8_t)wanted) {
        if (last) {
            for (double index = start; index >= 0; --index)
                if (bytes.data[(size_t)index] == (uint8_t)wanted) return ta_push_slot(state, ta_pack_value(TA_NUMBER, index));
        } else {
            for (double index = start; index < (double)bytes.length; ++index)
                if (bytes.data[(size_t)index] == (uint8_t)wanted)
                    return ta_push_slot(state, includes ? ta_pack_value(TA_BOOLEAN, 1) : ta_pack_value(TA_NUMBER, index));
        }
    }
    return ta_push_slot(state, missing);
}

/* sort and toSorted with no comparator (23.2.3.29, 23.2.3.33): ascending, by counting. */
static void ta_sort_bytes(uint8_t *bytes, size_t length)
{
    uint32_t counts[256] = {0};
    for (size_t index = 0; index < length; ++index) ++counts[bytes[index]];
    size_t at = 0;
    for (unsigned value = 0; value < 256; ++value)
        for (uint32_t count = counts[value]; count; --count) bytes[at++] = (uint8_t)value;
}

static void ta_reverse_bytes(uint8_t *bytes, size_t length)
{
    for (size_t low = 0, high = length; low + 1 < high; ++low, --high) {
        uint8_t byte = bytes[low];
        bytes[low] = bytes[high - 1];
        bytes[high - 1] = byte;
    }
}

/* Moves count bytes within one store, overlapping or not (copyWithin, set from the same store). */
static void ta_move_bytes(uint8_t *destination, const uint8_t *source, size_t count)
{
    if (destination < source)
        for (size_t index = 0; index < count; ++index) destination[index] = source[index];
    else
        for (size_t index = count; index > 0; --index) destination[index - 1] = source[index - 1];
}

/* set (23.2.3.26): a typed array's bytes, or an array-like's elements, from the offset. */
static bool ta_set_bytes(ta_tinyscript_executor *state, ta_byte_box *target, ta_native_arguments args)
{
    ta_binary64 source = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    double offset = 0;
    if (args.count > 1 && !ta_integer_of(state, args.values[1], &offset)) return false;
    if (offset < 0) return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
    const ta_byte_box *bytes = ta_byte_array_at(state, source);
    if (bytes) {
        if ((double)bytes->bytes.length + offset > (double)target->bytes.length)
            return ta_language_error(state, TA_ERROR_RANGEERROR, "offset is out of bounds");
        if (bytes->bytes.length) ta_move_bytes((uint8_t *)(uintptr_t)target->bytes.data + (size_t)offset, bytes->bytes.data, bytes->bytes.length);
        return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    }
    uint8_t kind = ta_tag_kind(source.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert undefined or null to object");
    if (!ta_object_type(kind) && kind != TA_STRING) return ta_push_slot(state, ta_pack_value(TA_VOID, 0)); /* ToObject has no length. */
    ta_byte_fill fill = {.source = source, .target = target, .offset = offset > ta_most_bytes ? (size_t)ta_most_bytes + 1 : (size_t)offset};
    return ta_fill_from_array_like(state, &fill) && ta_push_slot(state, ta_pack_value(TA_VOID, 0));
}

static bool ta_bytes_getter(ta_tinyscript_executor *state, uint32_t id, ta_binary64 receiver)
{
    if (id == TA_NATIVE_GET_TYPEDARRAY_BUFFER) {
        if (!ta_valid_bytes(state, receiver)) return false;
        return ta_unsupported(state, "ArrayBuffer: a typed array's buffer (there is no ArrayBuffer yet)");
    }
    const ta_byte_box *box = ta_valid_bytes(state, receiver);
    if (!box) return false;
    return ta_push_slot(state, ta_pack_value(TA_NUMBER, id == TA_NATIVE_GET_TYPEDARRAY_BYTEOFFSET ? box->offset : (double)box->bytes.length));
}

/* The methods that make a new Uint8Array or change one: fill, copyWithin, reverse, slice,
 * subarray, sort, toReversed, toSorted and with. */
static bool ta_bytes_change(ta_tinyscript_executor *state, const ta_typedarray_call *call)
{
    uint32_t id = call->id;
    ta_binary64 receiver = call->receiver;
    ta_native_arguments args = call->args;
    ta_byte_box *box = ta_byte_array_at(state, receiver);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 first = args.count ? args.values[0] : undefined, second = args.count > 1 ? args.values[1] : undefined;
    ta_binary64 third = args.count > 2 ? args.values[2] : undefined;
    size_t length = box->bytes.length;
    uint8_t *bytes = (uint8_t *)(uintptr_t)box->bytes.data;
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_FILL: {
            uint8_t byte;
            size_t start = 0, end = length;
            if (!ta_byte_of(state, first, &byte) || !ta_relative_argument(state, second, (ta_relative_index){length, &start}) ||
                !ta_relative_argument(state, third, (ta_relative_index){length, &end})) return false;
            for (size_t index = start; index < end; ++index) bytes[index] = byte;
            return ta_push_slot(state, receiver);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_COPYWITHIN: {
            size_t target = 0, start = 0, end = length;
            if (!ta_relative_argument(state, first, (ta_relative_index){length, &target}) || !ta_relative_argument(state, second, (ta_relative_index){length, &start}) ||
                !ta_relative_argument(state, third, (ta_relative_index){length, &end})) return false;
            size_t count = end > start ? end - start : 0;
            if (count > length - target) count = length - target;
            if (count) ta_move_bytes(bytes + target, bytes + start, count);
            return ta_push_slot(state, receiver);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_REVERSE:
            ta_reverse_bytes(bytes, length);
            return ta_push_slot(state, receiver);
        case TA_NATIVE_PROTO_TYPEDARRAY_SLICE: case TA_NATIVE_PROTO_TYPEDARRAY_SUBARRAY: {
            size_t start = 0, end = length;
            if (!ta_relative_argument(state, first, (ta_relative_index){length, &start}) || !ta_relative_argument(state, second, (ta_relative_index){length, &end})) return false;
            size_t count = end > start ? end - start : 0;
            if (id == TA_NATIVE_PROTO_TYPEDARRAY_SLICE) return ta_new_copy(state, (ta_bytes){box->bytes.data + start, count});
            /* A view of the same store (23.2.3.30). */
            return ta_new_bytes(state, (ta_byte_view){count, count ? box->store : 0, count ? box->offset + (uint32_t)start : 0}, undefined) != NULL;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_SORT: case TA_NATIVE_PROTO_TYPEDARRAY_TOSORTED: {
            if (ta_tag_kind(first.bits) != TA_VOID)
                return ta_callable(first) ? ta_unsupported(state, "sorting a typed array by a comparator (a native calls no guest code)")
                                          : ta_language_error(state, TA_ERROR_TYPEERROR, "The comparison function must be either a function or undefined");
            if (id == TA_NATIVE_PROTO_TYPEDARRAY_SORT) {
                ta_sort_bytes(bytes, length);
                return ta_push_slot(state, receiver);
            }
            if (!ta_new_copy(state, box->bytes)) return false;
            ta_sort_bytes((uint8_t *)(uintptr_t)ta_byte_array_at(state, *ta_peek(state, 0))->bytes.data, length);
            return true;
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_TOREVERSED:
            if (!ta_new_copy(state, box->bytes)) return false;
            ta_reverse_bytes((uint8_t *)(uintptr_t)ta_byte_array_at(state, *ta_peek(state, 0))->bytes.data, length);
            return true;
        case TA_NATIVE_PROTO_TYPEDARRAY_WITH: {
            double relative;
            uint8_t byte;
            if (!ta_integer_of(state, first, &relative) || !ta_byte_of(state, second, &byte)) return false;
            double index = relative >= 0 ? relative : (double)length + relative;
            if (!(index >= 0 && index < (double)length)) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid typed array index");
            if (!ta_new_copy(state, box->bytes)) return false;
            ((uint8_t *)(uintptr_t)ta_byte_array_at(state, *ta_peek(state, 0))->bytes.data)[(size_t)index] = byte;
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
    if (id >= TA_NATIVE_GET_TYPEDARRAY_BUFFER && id <= TA_NATIVE_GET_TYPEDARRAY_LENGTH) return ta_bytes_getter(state, id, receiver);
    /* get %TypedArray%.prototype[@@toStringTag] (23.2.3.38): the receiver's [[TypedArrayName]], and undefined, not a
     * TypeError, for any value that is not a typed array. */
    if (id == TA_NATIVE_GET_TYPEDARRAY_TOSTRINGTAG)
        return ta_byte_array_at(state, receiver) ? ta_ascii_value(state, ta_text("Uint8Array")) : ta_push_slot(state, ta_pack_value(TA_VOID, 0));
    ta_byte_box *box = ta_valid_bytes(state, receiver);
    if (!box) return false;
    ta_binary64 first = args.count ? args.values[0] : ta_pack_value(TA_VOID, 0);
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_AT: {
            double relative;
            if (!ta_integer_of(state, first, &relative)) return false;
            double index = relative >= 0 ? relative : (double)box->bytes.length + relative;
            if (!(index >= 0 && index < (double)box->bytes.length)) return ta_push_slot(state, ta_pack_value(TA_VOID, 0));
            return ta_push_slot(state, ta_pack_value(TA_NUMBER, box->bytes.data[(size_t)index]));
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_INCLUDES: case TA_NATIVE_PROTO_TYPEDARRAY_INDEXOF: case TA_NATIVE_PROTO_TYPEDARRAY_LASTINDEXOF:
            return ta_search_bytes(state, call, box->bytes);
        case TA_NATIVE_PROTO_TYPEDARRAY_JOIN: {
            double separator = (double)INT32_MIN + 1 + ',';
            if (ta_tag_kind(first.bits) != TA_VOID) {
                if (!ta_value_string(state, first)) return false;
                separator = ta_pop(state);
            }
            return ta_join_bytes(state, box->bytes, separator);
        }
        case TA_NATIVE_PROTO_TYPEDARRAY_KEYS: return ta_generic_array_iterator(state, receiver, TA_ITER_KEYS);
        case TA_NATIVE_PROTO_TYPEDARRAY_VALUES: return ta_generic_array_iterator(state, receiver, TA_ITER_VALUES);
        case TA_NATIVE_PROTO_TYPEDARRAY_ENTRIES: return ta_generic_array_iterator(state, receiver, TA_ITER_ENTRIES);
        case TA_NATIVE_PROTO_TYPEDARRAY_SET: return ta_set_bytes(state, box, args);
        default: return ta_bytes_change(state, call);
    }
}

bool ta_typedarray_store(ta_tinyscript_executor *state, ta_record *record, const ta_map_pair *pair)
{
    uint8_t byte;
    if (!ta_byte_of(state, (ta_binary64){.bits = pair->value}, &byte)) return false;
    const ta_byte_box *box = (const ta_byte_box *)record;
    double index = pair->key.value;
    if (index >= 0 && index < (double)box->bytes.length && index == (double)(size_t)index)
        ((uint8_t *)(uintptr_t)box->bytes.data)[(size_t)index] = byte;
    return true;
}

/* BYTES_PER_ELEMENT (23.2.6.1, 23.2.7.1): 1, read-only and permanent. */
bool ta_bytes_per_element(ta_tinyscript_executor *state, ta_record *record)
{
    ta_key key;
    if (!ta_ascii_value(state, ta_text("BYTES_PER_ELEMENT")) || !ta_property_key(state, ta_pop_slot(state), &key)) return false;
    key.read_only = key.permanent = true;
    return ta_hidden_field(state, record, (ta_property_entry){.key = key, .value = ta_pack_value(TA_NUMBER, 1)});
}

bool ta_typedarray_prototype(ta_tinyscript_executor *state)
{
    if (!ta_ensure_root(state) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    double base = ta_pop(state);
    ta_record *typed = ta_new_record_at(state, base);
    for (unsigned id = 1; id < TA_NATIVE_COUNT; ++id)
        if (ta_native_methods[id].owner == TA_TYPEDARRAY && !ta_hidden_field(state, typed, (ta_property_entry){.key = ta_native_key(id), .value = ta_pack_value(TA_NATIVE, id)}))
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
    if (!ta_new_record(state, typed, NULL)) return false;
    double handle = ta_pop(state);
    ta_record *prototype = ta_new_record_at(state, handle);
    if (!ta_hidden_field(state, prototype, (ta_property_entry){.key = ta_fixed_key(TA_FIELD_CONSTRUCTOR), .value = ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_UINT8ARRAY)}) ||
        !ta_bytes_per_element(state, prototype)) return false;
    return ta_push(state, handle);
}
