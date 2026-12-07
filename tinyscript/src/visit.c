/* Array's and %TypedArray%.prototype's callback methods as a native driver (d-native-builtins,
 * docs/native-drivers.md): forEach, map, filter, some, every, find, findLast, findIndex,
 * findLastIndex, reduce and reduceRight over an array receiver (23.1.3) or a typed array (23.2.3);
 * and the iteration driver (TA_DRIVER_ITERATE, at the end). The loop, the element reads and the result's writes are C; each callback
 * call is a request, and so is an index getter's (the element's Get). The driver never calls guest
 * code from C (d-native-reentry): every step ends in a request, a return or a throw.
 *
 * The receiver is an array or an ordinary object whose length C reads (ta_visit_length).
 *
 * The frame's operands (locals 1 to 7): the receiver O, the callback, thisArg (a reduce's accumulator),
 * len, k, the result A (a reduce's whether it has an accumulator), and the element's value kValue
 * after its Get. The step's word holds the visitor mode (ta_visitor_modes, 1 to 11) above the phase. */
#include "runtime.h"

enum { TA_VISIT_LIST = 1, TA_VISIT_CALLBACK, TA_VISIT_THIS, TA_VISIT_LENGTH, TA_VISIT_INDEX, TA_VISIT_RESULT, TA_VISIT_VALUE };
enum { TA_VISIT_ACCUMULATOR = TA_VISIT_THIS, TA_VISIT_ACCUMULATED = TA_VISIT_RESULT };
/* The modes, as array-visitors.xsl numbers them (its methods in order). */
enum {
    TA_VISIT_FOREACH = 1, TA_VISIT_MAP, TA_VISIT_FILTER, TA_VISIT_SOME, TA_VISIT_EVERY, TA_VISIT_FIND, TA_VISIT_FINDLAST,
    TA_VISIT_FINDINDEX, TA_VISIT_FINDLASTINDEX, TA_VISIT_REDUCE, TA_VISIT_REDUCERIGHT,
    TA_VISIT_FROM, /* %TypedArray%.from: no array-visitors.xsl method; its list's elements mapped into a typed array. */
    TA_VISIT_SLICE, /* %TypedArray%.prototype.slice with a species of its own: its result made, then copied into. */
    TA_VISIT_PARAMS, /* URLSearchParams.prototype.forEach: (value, name, params) per pair of its live list. */
    TA_VISIT_COLLECTION, /* Map's and Set's forEach: (value, key, receiver) per live entry, its cursor in len and k. */
    TA_VISIT_FLATMAP, /* Array.prototype.flatMap: each mapped value appended to A, an array's elements one level deep. */
    TA_VISIT_COMPUTE, /* getOrInsertComputed of Map and WeakMap: the callback's value for a missing key, stored. */
    TA_VISIT_MODES
};
/* A phase: the next index to visit, an index getter's result, a callback's result; a typed array's
 * TypedArraySpeciesCreate (from's TypedArrayCreateFromConstructor): its start, the constructor's
 * getter's result, the species getter's result, the constructor's result; from's start, its
 * source's iterator method, the list the iteration driver collected, an array-like's length (its
 * Get, then ToNumber of an object, a request of Number); and flatMap's flattening
 * of a mapped value (FlattenIntoArray at depth 1): a proxy's IsArray, its length's Get and
 * ToNumber, the next inner index, a proxy's has trap and its result, an inner element's Get; an
 * array's ArraySpeciesCreate (ta_array_species); and a receiver whose length C does not read
 * (ta_visit_generic): its length's Get and ToNumber, a proxy's IsArray, an element's HasProperty; and a
 * typed array result's element stored by TYPEDARRAY_SET_ELEMENT (ta_visit_typed_set). */
enum {
    TA_VISIT_NEXT, TA_VISIT_GOT, TA_VISIT_CALLED, TA_VISIT_CREATE, TA_VISIT_CONSTRUCTOR, TA_VISIT_SPECIES, TA_VISIT_MADE,
    TA_VISIT_FROM_START, TA_VISIT_FROM_METHOD, TA_VISIT_COLLECTED, TA_VISIT_FROM_LENGTH, TA_VISIT_FLAT_ISARRAY, TA_VISIT_FLAT_LENGTH,
    TA_VISIT_FLAT_NUMBER, TA_VISIT_FLAT_NEXT, TA_VISIT_FLAT_TRAP, TA_VISIT_FLAT_HAS, TA_VISIT_FLAT_GOT,
    TA_VISIT_ARRAY_CREATE, TA_VISIT_ARRAY_CONSTRUCTOR, TA_VISIT_ARRAY_SPECIES, TA_VISIT_ARRAY_MADE,
    TA_VISIT_LENGTH_READ, TA_VISIT_LENGTH_GOT, TA_VISIT_LENGTH_NUMBER, TA_VISIT_ISARRAY, TA_VISIT_HAS, TA_VISIT_STORED, TA_VISIT_PHASES = 32
};
/* An array's map, filter and flatMap whose ArraySpeciesCreate is not %Array%'s keep their result A
 * in a species box, an internal array [A, to] (to: filter's and flatMap's next index) with a null
 * prototype, which marks it, in the result operand; the default result is the array itself. */
enum { TA_SPECIES_RESULT, TA_SPECIES_TO, TA_SPECIES_FIELDS };
/* flatMap's mapped value being flattened, an internal array in the value operand: the value, the
 * next index of it, and its length. */
enum { TA_FLAT_SOURCE, TA_FLAT_INDEX, TA_FLAT_LENGTH, TA_FLAT_FIELDS };
/* At most this many absent indices are skipped in one step: a sparse array's holes cost fuel too. */
enum { TA_VISIT_SKIP = 256 };

static bool ta_visit_reverse(unsigned mode)
{
    return mode == TA_VISIT_FINDLAST || mode == TA_VISIT_FINDLASTINDEX || mode == TA_VISIT_REDUCERIGHT;
}

static bool ta_visit_reduces(unsigned mode)
{
    return mode == TA_VISIT_REDUCE || mode == TA_VISIT_REDUCERIGHT;
}

static uint32_t ta_visit_step(unsigned mode, unsigned phase)
{
    return mode * TA_VISIT_PHASES + phase;
}

/* The species box in the result operand, or NULL for a default result. */
static const ta_array *ta_species_box(const ta_tinyscript_executor *state, ta_binary64 result)
{
    if (ta_tag_kind(result.bits) != TA_ARRAY) return NULL;
    const ta_array *box = ta_array_at(state, ta_unpack_scalar(result));
    return box && box->prototype.bits == ta_pack_value(TA_NULL, 0).bits && box->elements.dense &&
        box->elements.size == TA_SPECIES_FIELDS ? box : NULL;
}

/* The result an array's map, filter or flatMap returns: A from its species box, or the array. */
static ta_binary64 ta_visit_result(const ta_tinyscript_executor *state, ta_binary64 result)
{
    const ta_array *box = ta_species_box(state, result);
    return box ? (ta_binary64){.bits = box->elements.values[TA_SPECIES_RESULT]} : result;
}

/* CreateDataPropertyOrThrow(A, index, value) on an array's map, filter or flatMap result; append
 * takes filter's and flatMap's next index (to). A default result is an array only this call holds; a
 * species' A is any object, defined on as Object.defineProperty does (a refusal is a TypeError). */
typedef struct { ta_binary64 result; double index; ta_binary64 value; bool append; } ta_visit_definition;

static bool ta_visit_put(ta_tinyscript_executor *state, const ta_visit_definition *entry)
{
    const ta_array *box = ta_species_box(state, entry->result);
    if (!box) {
        const ta_array *list = ta_array_at(state, ta_unpack_scalar(entry->result));
        if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        double index = entry->append ? list->length : entry->index;
        if (!ta_push_slot(state, entry->result) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) ||
            !ta_push_slot(state, entry->value) || !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
        return true;
    }
    ta_binary64 target = {.bits = box->elements.values[TA_SPECIES_RESULT]};
    double index = entry->append ? (ta_binary64){.bits = box->elements.values[TA_SPECIES_TO]}.number : entry->index;
    if (ta_proxy_object(state, target)) return ta_unsupported(state, "an array species result that is a Proxy");
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
        .values = {[TA_DESC_VALUE] = entry->value, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY, target, ta_index_key(index), input}))
        return false;
    ta_drop(state, 1);
    if (!entry->append) return true;
    if (!ta_push_slot(state, entry->result) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_SPECIES_TO)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, index + 1)) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* Whether %TypedArray%.prototype's method drives a typed array: an Array method's visit, the kind
 * TA_DRIVER_VISIT_ARRAYLIKE, reads one as an array-like instead. Every index below len is present,
 * its Get undefined once out of bounds; map's and filter's results are typed arrays. */
static bool ta_visit_typed(const ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_driver_kind_of(driver) == TA_DRIVER_VISIT && ta_byte_array_at(state, driver->locals[TA_VISIT_LIST]) != NULL;
}

/* The element at index of the receiver, as HasProperty and Get read it: false in *present when no
 * own or inherited property has the index; its raw word otherwise, which may be an accessor. */
typedef struct { uint64_t raw; bool present; } ta_visit_element;

static ta_visit_element ta_visit_read(ta_tinyscript_executor *state, ta_binary64 list, double index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (array && array->elements.dense && index < array->elements.size)
        return (ta_visit_element){array->elements.values[(uint32_t)index], true};
    ta_visit_element element = {0};
    ta_key key = ta_index_key(index);
    element.present = ta_chain_lookup(state, (ta_key_query){list, &key}, &element.raw);
    return element;
}

static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

/* A driver and its method's mode. */
typedef struct { ta_frame *driver; unsigned mode; } ta_visit;

/* TypedArraySpeciesCreate(O, «count») (23.2.4.1) made: map's A before its loop, or filter's after
 * it, which takes the kept elements (the result operand, an array). */
static bool ta_visit_made(ta_tinyscript_executor *state, const ta_visit *visit, ta_binary64 made)
{
    ta_binary64 *locals = visit->driver->locals;
    if (visit->mode == TA_VISIT_SLICE) { /* 23.2.3.27 steps 14 and 15: the elements from k, read and set one by one. */
        double start = locals[TA_VISIT_INDEX].number, count = locals[TA_VISIT_LENGTH].number;
        if (count > 0 && ta_detached_view(state, locals[TA_VISIT_LIST])) return ta_detached_error(state);
        double end = start + count, length = ta_typed_length(state, locals[TA_VISIT_LIST]);
        if (end > length) end = length;
        for (double index = start; index < end; ++index) {
            ta_binary64 value;
            if (!ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = index}, &value) ||
                !ta_typed_write(state, &(ta_typed_slot){made, index - start, value})) return false;
        }
        return ta_driver_return(state, visit->driver, made);
    }
    if (visit->mode == TA_VISIT_MAP || visit->mode == TA_VISIT_FROM) {
        locals[TA_VISIT_RESULT] = made;
        return ta_visit_next(state, visit->driver, visit->mode);
    }
    const ta_array *kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    if (!kept) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t index = 0; index < kept->length; ++index) {
        ta_binary64 value = {.bits = ta_visit_read(state, locals[TA_VISIT_RESULT], index).raw};
        if (!ta_typed_write(state, &(ta_typed_slot){made, index, value})) return false;
        kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    }
    return ta_driver_return(state, visit->driver, made);
}

/* The species' count: len for map, the kept elements' for filter. */
static double ta_visit_count(const ta_tinyscript_executor *state, const ta_visit *visit)
{
    ta_binary64 *locals = visit->driver->locals;
    if (visit->mode == TA_VISIT_MAP || visit->mode == TA_VISIT_FROM || visit->mode == TA_VISIT_SLICE) return locals[TA_VISIT_LENGTH].number;
    const ta_array *kept = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
    return kept ? kept->length : 0;
}

/* The steps of TypedArraySpeciesCreate after its start (ta_visit_create) read O.constructor: with
 * the constructor (CONSTRUCTOR), its @@species (SPECIES), or the species constructor's result
 * (MADE). The value operand holds the constructor, then the species. A plain read is C; a getter is
 * a request, and the intrinsic %TypedArray%[@@species] answers its receiver. */
typedef struct { unsigned phase; ta_binary64 value; } ta_visit_outcome;

static bool ta_visit_species(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    unsigned phase = outcome->phase;
    ta_binary64 value = outcome->value;
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, list = locals[TA_VISIT_LIST];
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 fallback = visit->mode == TA_VISIT_FROM ? undefined : ta_typed_constructor(state, list);
    double count = ta_visit_count(state, visit);
    if (phase == TA_VISIT_CONSTRUCTOR) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_VOID) value = fallback;
        else if (!ta_object_type(kind)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object.constructor is not an object");
        else {
            if (ta_proxy_object(state, value)) return ta_unsupported(state, "a typed array's constructor that is a Proxy");
            locals[TA_VISIT_VALUE] = value;
            ta_binary64 holder = value;
            if (!ta_function_properties(state, &holder)) return false;
            ta_key key = ta_protocol_key(TA_WELL_KNOWN_SPECIES);
            uint64_t raw = undefined.bits;
            ta_chain_lookup(state, (ta_key_query){holder, &key}, &raw);
            if (ta_tag_kind(raw) == TA_ACCESSOR) {
                ta_accessor_descriptor pair;
                if (!ta_accessor_pair(state, raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (pair.get.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GET_TYPEDARRAY_SPECIES).bits) raw = locals[TA_VISIT_VALUE].bits;
                else if (ta_callable(pair.get))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, locals[TA_VISIT_VALUE], NULL, 0,
                        ta_visit_step(visit->mode, TA_VISIT_SPECIES)});
                else raw = undefined.bits;
            }
            value = (ta_binary64){.bits = raw};
        }
        phase = TA_VISIT_SPECIES;
    }
    if (phase == TA_VISIT_SPECIES) {
        uint8_t kind = ta_tag_kind(value.bits);
        if (visit->mode == TA_VISIT_FROM && ta_tag_kind(value.bits) == TA_NATIVE &&
            ta_typedarray_type((uint32_t)ta_unpack_scalar(value)) >= 0) { /* An intrinsic constructor: made in C. */
            if (!ta_typed_create(state, &(ta_typed_shape){(uint8_t)ta_typedarray_type((uint32_t)ta_unpack_scalar(value)), count})) return false;
            return ta_visit_made(state, visit, ta_pop_slot(state));
        }
        if (visit->mode != TA_VISIT_FROM && (kind == TA_VOID || kind == TA_NULL || value.bits == fallback.bits)) {
            if (!ta_typed_create(state, &(ta_typed_shape){(uint8_t)ta_typedarray_type((uint32_t)ta_unpack_scalar(fallback)), count})) return false;
            return ta_visit_made(state, visit, ta_pop_slot(state));
        }
        if (!ta_require_constructor(state, value) || !ta_construct_receiver(state, value, value)) return false;
        ta_binary64 receiver = ta_pop_slot(state), arguments[1] = {ta_pack_value(TA_NUMBER, count)};
        /* A primitive the constructor returns leaves its receiver, no typed array: the check's TypeError. */
        return ta_driver_construct(state, driver, &(ta_driver_call_spec){value, receiver, arguments, 1,
            ta_visit_step(visit->mode, TA_VISIT_MADE)});
    }
    ta_binary64 exemplar = visit->mode == TA_VISIT_FROM ? undefined : list;
    if (!ta_typed_species_result(state, &(ta_typed_species){value, exemplar, count})) return false;
    return ta_visit_made(state, visit, value);
}

/* TypedArraySpeciesCreate's start: Get(O, "constructor"), a request when it is a getter; from's
 * TypedArrayCreateFromConstructor(C, «len») takes its constructor as the species. */
static bool ta_visit_create(ta_tinyscript_executor *state, const ta_visit *visit)
{
    if (visit->mode == TA_VISIT_FROM)
        return ta_visit_species(state, visit, &(ta_visit_outcome){TA_VISIT_SPECIES, visit->driver->locals[TA_VISIT_VALUE]});
    ta_binary64 list = visit->driver->locals[TA_VISIT_LIST];
    ta_key key = ta_fixed_key(TA_FIELD_CONSTRUCTOR);
    uint64_t raw = ta_pack_value(TA_VOID, 0).bits;
    ta_chain_lookup(state, (ta_key_query){list, &key}, &raw);
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (ta_callable(pair.get))
            return ta_driver_call(state, visit->driver, &(ta_driver_call_spec){pair.get, list, NULL, 0,
                ta_visit_step(visit->mode, TA_VISIT_CONSTRUCTOR)});
        raw = ta_pack_value(TA_VOID, 0).bits;
    }
    return ta_visit_species(state, visit, &(ta_visit_outcome){TA_VISIT_CONSTRUCTOR, {.bits = raw}});
}

static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

/* ArraySpeciesCreate(O, n) (10.4.2.3) for an array's map (n is len), filter or flatMap (n is 0)
 * whose species is not plainly %Array%: C = O.constructor, then C[@@species] when C is an object
 * (null is undefined), each with ta_driver_get, a getter or a proxy a request; undefined or %Array%
 * is ArrayCreate(n) in C (a RangeError past 2^32 - 1), any other constructor is constructed with n
 * as a request, its A kept in a species box (ARRAY_MADE). */
static bool ta_array_species(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, value = outcome->value, undefined = ta_pack_value(TA_VOID, 0);
    unsigned phase = outcome->phase;
    if (phase == TA_VISIT_ARRAY_MADE) { /* A constructor's primitive result leaves its receiver, in the value operand. */
        if (!ta_object_type(ta_tag_kind(value.bits))) value = locals[TA_VISIT_VALUE];
        locals[TA_VISIT_VALUE] = undefined;
        const ta_binary64 fields[TA_SPECIES_FIELDS] = {value, ta_pack_value(TA_NUMBER, 0)};
        if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_SPECIES_FIELDS}, false)) return false;
        ta_binary64 box = ta_pop_slot(state);
        ta_array *array = ta_writable_array(state, ta_array_at(state, ta_unpack_scalar(box)), ta_unpack_scalar(box));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        array->prototype = ta_pack_value(TA_NULL, 0);
        driver->locals[TA_VISIT_RESULT] = box;
        return ta_visit_next(state, driver, visit->mode);
    }
    if (phase == TA_VISIT_ARRAY_CREATE) {
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_VISIT_LIST], ta_pack_value(TA_STRING, TA_FIELD_CONSTRUCTOR),
            ta_visit_step(visit->mode, TA_VISIT_ARRAY_CONSTRUCTOR), &value});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        phase = TA_VISIT_ARRAY_CONSTRUCTOR;
    }
    if (phase == TA_VISIT_ARRAY_CONSTRUCTOR && ta_other_realm_array(state, value)) value = undefined;
    if (phase == TA_VISIT_ARRAY_CONSTRUCTOR && ta_object_type(ta_tag_kind(value.bits))) {
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_SPECIES),
            ta_visit_step(visit->mode, TA_VISIT_ARRAY_SPECIES), &value});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        phase = TA_VISIT_ARRAY_SPECIES;
    }
    if (phase == TA_VISIT_ARRAY_SPECIES && ta_tag_kind(value.bits) == TA_NULL) value = undefined;
    double count = visit->mode == TA_VISIT_MAP ? locals[TA_VISIT_LENGTH].number : 0;
    if (ta_tag_kind(value.bits) == TA_VOID || value.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_ARRAY).bits) {
        if (count > 4294967295.0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        driver->locals[TA_VISIT_RESULT] = ta_pack_value(TA_ARRAY, ta_pop(state));
        return ta_visit_next(state, driver, visit->mode);
    }
    if (!ta_require_constructor(state, value) || !ta_construct_receiver(state, value, value)) return false;
    ta_binary64 receiver = ta_pop_slot(state), arguments[1] = {ta_pack_value(TA_NUMBER, count)};
    locals[TA_VISIT_VALUE] = receiver;
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){value, receiver, arguments, 1, ta_visit_step(visit->mode, TA_VISIT_ARRAY_MADE)});
}

/* Whether the receiver's elements are read through Reflect.has and Reflect.get (a proxy, a String
 * object, a function, a module namespace: objects whose own indices C does not model); an array
 * and an ordinary object are read in C (ta_visit_read). */
static bool ta_visit_exotic(ta_tinyscript_executor *state, ta_binary64 list)
{
    uint8_t kind = ta_tag_kind(list.bits);
    if (ta_proxy_object(state, list)) return true;
    if (kind == TA_ARRAY) return false;
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(list)) : NULL;
    return !record || record->indices != TA_INDICES_NONE;
}

/* A receiver whose length C does not read (ta_visit_length): LengthOfArrayLike(O) as steps, its
 * Get with ta_driver_get and an object's ToNumber a request of Number; then the callback's check,
 * then map's, filter's and flatMap's ArraySpeciesCreate (IsArray of a proxy a request of
 * Array.isArray: only an array has a species of its own). An element's HasProperty of an exotic
 * receiver is answered at HAS. */
static bool ta_visit_generic(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, value = outcome->value;
    unsigned mode = visit->mode, phase = outcome->phase;
    if (phase == TA_VISIT_HAS) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        if (ta_pop(state) == 0) {
            locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
            return ta_visit_next(state, driver, mode);
        }
        const ta_binary64 arguments[3] = {locals[TA_VISIT_LIST], locals[TA_VISIT_INDEX], locals[TA_VISIT_LIST]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, ta_visit_step(mode, TA_VISIT_GOT)});
    }
    if (phase == TA_VISIT_ISARRAY) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        bool array = ta_pop(state) != 0;
        return ta_array_species(state, visit, &(ta_visit_outcome){array ? TA_VISIT_ARRAY_CREATE : TA_VISIT_ARRAY_SPECIES, ta_pack_value(TA_VOID, 0)});
    }
    if (phase == TA_VISIT_LENGTH_READ) {
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_VISIT_LIST], ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
            ta_visit_step(mode, TA_VISIT_LENGTH_GOT), &value});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        phase = TA_VISIT_LENGTH_GOT;
    }
    if (phase == TA_VISIT_LENGTH_GOT) {
        if (ta_object_type(ta_tag_kind(value.bits)))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                ta_pack_value(TA_VOID, 0), &value, 1, ta_visit_step(mode, TA_VISIT_LENGTH_NUMBER)});
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        value = ta_pop_slot(state);
    }
    double n = value.number; /* ToLength. */
    double length = !(n >= 1) ? 0 : n >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)n;
    locals[TA_VISIT_LENGTH].number = length;
    locals[TA_VISIT_INDEX].number = ta_visit_reverse(mode) ? length - 1 : 0;
    if (!ta_callable(locals[TA_VISIT_CALLBACK])) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    if (mode != TA_VISIT_MAP && mode != TA_VISIT_FILTER && mode != TA_VISIT_FLATMAP) return ta_visit_next(state, driver, mode);
    ta_binary64 list = locals[TA_VISIT_LIST];
    if (ta_proxy_object(state, list))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_ARRAY_ISARRAY),
            ta_pack_value(TA_VOID, 0), &list, 1, ta_visit_step(mode, TA_VISIT_ISARRAY)});
    return ta_array_species(state, visit, &(ta_visit_outcome){TA_VISIT_ARRAY_SPECIES, ta_pack_value(TA_VOID, 0)});
}

static bool ta_visit_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    bool typed = ta_visit_typed(state, driver);
    if (typed && mode == TA_VISIT_MAP) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
    if (typed && mode == TA_VISIT_FILTER) return ta_visit_create(state, &(ta_visit){driver, mode});
    if (mode == TA_VISIT_FROM) return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
    switch (mode) {
        case TA_VISIT_MAP: {
            /* ArraySpeciesCreate(O, len): its holes stay, and its length is len; a species made its A with len. */
            if (ta_species_box(state, locals[TA_VISIT_RESULT])) return ta_driver_return(state, driver, ta_visit_result(state, locals[TA_VISIT_RESULT]));
            const ta_array *existing = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
            ta_array *result = existing ? ta_writable_array(state, existing, ta_unpack_scalar(locals[TA_VISIT_RESULT])) : NULL;
            if (!result) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
            if (result->length < locals[TA_VISIT_LENGTH].number) result->length = (uint32_t)locals[TA_VISIT_LENGTH].number;
            return ta_driver_return(state, driver, locals[TA_VISIT_RESULT]);
        }
        case TA_VISIT_FILTER: case TA_VISIT_FLATMAP: return ta_driver_return(state, driver, ta_visit_result(state, locals[TA_VISIT_RESULT]));
        case TA_VISIT_SOME: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
        case TA_VISIT_EVERY: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: return ta_driver_return(state, driver, ta_pack_value(TA_NUMBER, -1));
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT:
            if (locals[TA_VISIT_ACCUMULATED].number == 0) {
                state->hot.value_count = driver->value_base;
                ta_pop_frame(state);
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Reduce of empty array with no initial value");
            }
            return ta_driver_return(state, driver, locals[TA_VISIT_ACCUMULATOR]);
        default: return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
    }
}

/* The callback's call for the element whose value is in kValue: (kValue, k, O) with thisArg, or a
 * reduce's (accumulator, kValue, k, O). A reduce without an accumulator takes the element as its
 * first and goes on to the next index. */
static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

/* Set(A, k, value, true) of a typed array result A at k (TypedArraySetElement): a primitive's in C;
 * an object's ToNumber or ToBigInt can be guest code, so it is a request of the restartable native
 * TYPEDARRAY_SET_ELEMENT, answered at STORED, which goes on to the next element (requested set). */
typedef struct { ta_binary64 value; bool requested; } ta_visit_store;

static bool ta_visit_typed_set(ta_tinyscript_executor *state, const ta_visit *visit, ta_visit_store *store)
{
    ta_binary64 *locals = visit->driver->locals;
    if (!ta_object_type(ta_tag_kind(store->value.bits)))
        return ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, store->value});
    store->requested = true;
    const ta_binary64 arguments[3] = {locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX], store->value};
    return ta_driver_call(state, visit->driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_TYPEDARRAY_SET_ELEMENT),
        locals[TA_VISIT_RESULT], arguments, 3, ta_visit_step(visit->mode, TA_VISIT_STORED)});
}

static bool ta_visit_call(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    if (ta_visit_reduces(mode) && locals[TA_VISIT_ACCUMULATED].number == 0) {
        locals[TA_VISIT_ACCUMULATOR] = locals[TA_VISIT_VALUE];
        locals[TA_VISIT_ACCUMULATED] = (ta_binary64){.number = 1};
        locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
        return ta_visit_next(state, driver, mode);
    }
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (mode == TA_VISIT_FROM) { /* mapfn(kValue, k) with thisArg, or with no mapfn the value as it is. */
        if (ta_tag_kind(locals[TA_VISIT_CALLBACK].bits) == TA_VOID) {
            ta_visit_store store = {locals[TA_VISIT_VALUE], false};
            if (!ta_visit_typed_set(state, &(ta_visit){driver, mode}, &store)) return false;
            if (store.requested) return true;
            locals[TA_VISIT_INDEX].number += 1;
            return ta_visit_next(state, driver, mode);
        }
        ta_binary64 arguments[2] = {locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 2,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
    if (ta_visit_reduces(mode)) {
        ta_binary64 arguments[4] = {locals[TA_VISIT_ACCUMULATOR], locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX], locals[TA_VISIT_LIST]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], undefined, arguments, 4,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
    ta_binary64 arguments[3] = {locals[TA_VISIT_VALUE], locals[TA_VISIT_INDEX], locals[TA_VISIT_LIST]};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
        ta_visit_step(mode, TA_VISIT_CALLED)});
}

/* The callback's prepared function when a visit or a sort runs it without leaving the driver
 * (ta_visit_run_fast): a single pure returning register block; or, on a host that runs the module's
 * functions itself (state->external_call), any of the module's functions. NULL otherwise. */
static const ta_prepared_function *ta_visit_fast_function(const ta_tinyscript_executor *state, ta_binary64 callback)
{
    if (ta_tag_kind(callback.bits) != TA_FUNCTION) return NULL;
    uint32_t slot = ta_function_target(state, ta_unpack_scalar(callback));
    if (slot < TA_FIRST_GUEST_SLOT || !state->module->table_count ||
        slot >= state->module->tables[0].length || state->module->tables[0].slots[slot] == 0)
        return NULL;
    const ta_prepared_function *fn = &state->module->functions[state->module->tables[0].slots[slot] - 1];
    if (__builtin_expect(state->external_call != NULL, 0))
        return ta_bound_at(state, callback) || ta_proxy_object(state, callback) ? NULL : fn;
    return fn->fast_entry ? fn : NULL;
}

/* A fast loop's call of its callback (ta_visit_fast_function): transactional, undone when it bails
 * (ta_run_fast_function); or the host runs it to its end (external_call), the generic entry's window
 * laid out as ta_call_native lays it out. The callback may then change the list, grow the heap or
 * throw, so a loop reads its list again after each call. False with nothing done when it bails or the
 * host declines, or with the error pending (a thrown value on the stack's top) when it failed. */
static bool ta_visit_run_fast(ta_tinyscript_executor *state, const ta_prepared_function *fn, ta_fast_call *call)
{
    if (__builtin_expect(state->external_call == NULL, 1)) return ta_run_fast_function(state, fn, call);
    uint32_t wanted = fn->type->count - 4u, count = call->count;
    /* More than it takes, to a function that reads only its formals: those (d-call-overflow). */
    if (count > wanted && fn->argument_reach && fn->argument_reach - 1u <= wanted) count = fn->argument_reach - 1u;
    uint32_t base = state->hot.value_count;
    if (count > wanted || base + wanted + 4u > TA_VALUE_DEPTH) return false;
    state->hot.values[base] = call->receiver;
    for (uint32_t i = 0; i < wanted; ++i) state->hot.values[base + 1 + i] = i < count ? call->arguments[i] : ta_pack_value(TA_VOID, 0);
    state->hot.value_count = base + wanted + 1;
    if (!ta_push_slot(state, call->callee) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) || !ta_push(state, count))
        return false;
    if (!state->external_call(state, (uint32_t)(fn - state->module->functions))) {
        state->hot.value_count = base;
        return false;
    }
    if (state->hot.pending_error || state->hot.status != TA_TINYSCRIPT_YIELD) return false;
    if (state->hot.value_count <= base) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    call->result = state->hot.values[state->hot.value_count - 1];
    call->cost = 0;
    state->hot.value_count = base;
    return true;
}

/* getOrInsertComputed's value stored for its key in the Map or WeakMap after the callback ran: an
 * entry the callback inserted for the key is overwritten (24.1.3.8, 24.3.3.4). */
typedef struct { ta_binary64 map, key, value; } ta_map_entry;

static bool ta_compute_store(ta_tinyscript_executor *state, const ta_map_entry *entry)
{
    ta_map_pair pair = {.key = {.type = ta_tag_kind(entry->key.bits), .value = ta_unpack_scalar(entry->key)}, .value = entry->value.bits};
    ta_ordered_table *map = ta_table_at(state, ta_unpack_scalar(entry->map), ta_tag_kind(entry->map.bits));
    if (!map || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return ta_map_put(map, &pair, ta_heap_arena(state)) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* Map's and Set's forEach from the cursor (len, k): the next live entry's callback(value, key,
 * receiver) with thisArg, the collection read again at each entry, so entries the callback adds are
 * visited and those it deletes are not (24.1.3.5, 24.2.3.6). A fast callback runs here, entry after
 * entry, until it bails or the fuel is low; then the entry's call is a request. */
static bool ta_visit_entry(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, collection = locals[TA_VISIT_RESULT];
    uint8_t kind = ta_tag_kind(collection.bits);
    const ta_prepared_function *fn = ta_visit_fast_function(state, locals[TA_VISIT_CALLBACK]);
    for (;;) {
        const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(collection), kind);
        if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_table_cursor cursor = {(uint64_t)locals[TA_VISIT_INDEX].number, (uint32_t)locals[TA_VISIT_LENGTH].number};
        uint32_t slot = ta_table_advance(table, &cursor);
        if (!slot) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
        const ta_key *entry = &table->entries[slot - 1].key;
        ta_binary64 key = ta_pack_value(entry->type, entry->value);
        ta_binary64 arguments[3] = {kind == TA_MAP ? (ta_binary64){.bits = table->values[slot - 1]} : key, key, locals[TA_VISIT_LIST]};
        if (fn && state->native.journal.fuel >= 4) {
            ta_cell_undo_log undo = {0};
            uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
            ta_fast_call call = {.callee = locals[TA_VISIT_CALLBACK], .receiver = locals[TA_VISIT_THIS], .arguments = arguments,
                .count = 3, .budget = limit, .undo = &undo};
            if (ta_visit_run_fast(state, fn, &call)) {
                state->native.journal.fuel -= (uint64_t)call.cost + 2;
                locals[TA_VISIT_INDEX].number = (double)cursor.after;
                locals[TA_VISIT_LENGTH].number = cursor.hint;
                continue;
            }
            if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
            fn = NULL; /* Bailed with nothing done: this entry's call is a request, as every later one. */
        }
        locals[TA_VISIT_INDEX].number = (double)cursor.after;
        locals[TA_VISIT_LENGTH].number = cursor.hint;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
            ta_visit_step(TA_VISIT_COLLECTION, TA_VISIT_CALLED)});
    }
}

/* Runs dense-array iterations whose callback is a single pure returning register block without
 * leaving the driver; returns true when the visit finished or paused, false to fall back to the
 * general path at the current index. */
static bool ta_visit_fast(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    ta_binary64 list = locals[TA_VISIT_LIST], callback = locals[TA_VISIT_CALLBACK];
    if (mode == TA_VISIT_FROM || mode == TA_VISIT_FLATMAP || ta_species_box(state, locals[TA_VISIT_RESULT])) return false;
    bool typed = ta_visit_typed(state, driver);
    if (!typed && ta_tag_kind(list.bits) != TA_ARRAY) return false;
    const ta_prepared_function *fn = ta_visit_fast_function(state, callback);
    if (!fn || (fn == state->hot.visit_bailed && driver == state->hot.visit_bailed_driver)) return false;
    const ta_array *array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
    if (!typed && (!array || !array->elements.dense)) return false;
    bool reverse = ta_visit_reverse(mode), reduces = ta_visit_reduces(mode);
    double length = locals[TA_VISIT_LENGTH].number;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    for (;;) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= length) return ta_visit_finish(state, driver, mode);
        if (state->native.journal.fuel < 4) return false;
        if (__builtin_expect(state->external_call != NULL, 0)) { /* The last callback may have changed the list. */
            if (typed ? ta_detached_view(state, list) : !(array = ta_array_at(state, ta_unpack_scalar(list))) || !array->elements.dense)
                return false;
        }
        ta_binary64 element;
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = list, .index = k}, &element)) return false;
        } else {
            if (k < 0 || k >= array->elements.size) return false;
            element.bits = array->elements.values[(uint32_t)k];
            if (ta_tag_kind(element.bits) == TA_ACCESSOR) return false;
        }
        if (reduces && locals[TA_VISIT_ACCUMULATED].number == 0) {
            locals[TA_VISIT_ACCUMULATOR] = element;
            locals[TA_VISIT_ACCUMULATED] = (ta_binary64){.number = 1};
            locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
            continue;
        }
        ta_binary64 args[4];
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = callback, .arguments = args, .budget = limit, .undo = &undo};
        if (reduces) {
            args[0] = locals[TA_VISIT_ACCUMULATOR];
            args[1] = element;
            args[2] = ta_pack_value(TA_NUMBER, k);
            args[3] = list;
            call.receiver = undefined;
            call.count = 4;
        } else {
            args[0] = element;
            args[1] = ta_pack_value(TA_NUMBER, k);
            args[2] = list;
            call.receiver = locals[TA_VISIT_THIS];
            call.count = 3;
        }
        if (!ta_visit_run_fast(state, fn, &call)) {
            /* A callback that bails here does so again on its next element: the rest of this visit
             * calls it through the driver. */
            state->hot.visit_bailed = fn;
            state->hot.visit_bailed_driver = driver;
            return false;
        }
        state->native.journal.fuel -= (uint64_t)call.cost + 2;
        ta_binary64 value = call.result;
        if (reduces) {
            locals[TA_VISIT_ACCUMULATOR] = value;
        } else if (mode == TA_VISIT_MAP && typed) {
            if (!ta_typed_write(state, &(ta_typed_slot){locals[TA_VISIT_RESULT], k, value})) return false;
        } else if (mode == TA_VISIT_MAP) {
            if (!ta_push_slot(state, locals[TA_VISIT_RESULT]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, k)) ||
                !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
            ta_drop(state, 1);
            array = ta_array_at(state, ta_unpack_scalar(list));
            if (!array || !array->elements.dense) {
                locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                return false;
            }
        } else if (mode != TA_VISIT_FOREACH) {
            if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
            bool truth = ta_pop(state) != 0;
            if (mode == TA_VISIT_FILTER) {
                if (truth) {
                    const ta_array *result = ta_array_at(state, ta_unpack_scalar(locals[TA_VISIT_RESULT]));
                    if (!result || !ta_push_slot(state, locals[TA_VISIT_RESULT]) ||
                        !ta_push_slot(state, ta_pack_value(TA_NUMBER, result->length)) ||
                        !ta_push_slot(state, element) || !ta_define_array_result(state)) return false;
                    ta_drop(state, 1);
                    array = typed ? NULL : ta_array_at(state, ta_unpack_scalar(list));
                    if (!typed && (!array || !array->elements.dense)) {
                        locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                        return false;
                    }
                }
            } else if (mode == TA_VISIT_SOME && truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
            else if (mode == TA_VISIT_EVERY && !truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
            else if ((mode == TA_VISIT_FIND || mode == TA_VISIT_FINDLAST) && truth) return ta_driver_return(state, driver, element);
            else if ((mode == TA_VISIT_FINDINDEX || mode == TA_VISIT_FINDLASTINDEX) && truth)
                return ta_driver_return(state, driver, ta_pack_value(TA_NUMBER, k));
        }
        locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
    }
}

/* From k: the next present index (HasProperty), its value read (Get, an index getter's a request of
 * its own), then the callback's call; past the last index, the result. */
static bool ta_visit_next(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    if (mode == TA_VISIT_PARAMS) { /* The list is read again at each index: the callback may change it. */
        ta_binary64 *locals = driver->locals;
        ta_params_pair pair = {.index = (uint32_t)locals[TA_VISIT_INDEX].number};
        if (!ta_params_entry(state, locals[TA_VISIT_LIST], &pair)) return false;
        if (!pair.present) return ta_driver_return(state, driver, ta_pack_value(TA_VOID, 0));
        ta_binary64 arguments[3] = {pair.value, pair.name, locals[TA_VISIT_LIST]};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_VISIT_CALLBACK], locals[TA_VISIT_THIS], arguments, 3,
            ta_visit_step(mode, TA_VISIT_CALLED)});
    }
    if (mode == TA_VISIT_COLLECTION) return ta_visit_entry(state, driver);
    if (mode == TA_VISIT_COMPUTE)
        return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_VISIT_CALLBACK], ta_pack_value(TA_VOID, 0),
            &driver->locals[TA_VISIT_VALUE], 1, ta_visit_step(mode, TA_VISIT_CALLED)});
    if (ta_visit_fast(state, driver, mode)) return true;
    if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
    ta_binary64 *locals = driver->locals;
    bool reverse = ta_visit_reverse(mode), typed = ta_visit_typed(state, driver);
    /* from with no mapfn writes each value as it reads it, with no request. */
    bool copies = mode == TA_VISIT_FROM && ta_tag_kind(locals[TA_VISIT_CALLBACK].bits) == TA_VOID;
    for (unsigned skipped = 0;; ++skipped) {
        double k = locals[TA_VISIT_INDEX].number;
        if (reverse ? k < 0 : k >= locals[TA_VISIT_LENGTH].number) return ta_visit_finish(state, driver, mode);
        if (skipped == TA_VISIT_SKIP) { /* Holes or copies for this step's fuel: the run loop resumes the scan. */
            ta_driver_continue(driver, ta_visit_step(mode, TA_VISIT_NEXT));
            return true;
        }
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = k}, &value)) return false;
        } else if (ta_byte_array_at(state, locals[TA_VISIT_LIST])) {
            /* An Array method's typed receiver: HasProperty is IsValidIntegerIndex, false past a
             * shrunk buffer's end; its elements have no getters. */
            if (!(k < ta_typed_length(state, locals[TA_VISIT_LIST])) && !(mode >= TA_VISIT_FIND && mode <= TA_VISIT_FINDLASTINDEX)) {
                locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                continue;
            }
            if (!ta_typed_read(state, &(ta_typed_slot){.array = locals[TA_VISIT_LIST], .index = k}, &value)) return false;
        } else if (ta_visit_exotic(state, locals[TA_VISIT_LIST])) {
            /* HasProperty, then Get, as requests; the find methods and from Get every index. */
            bool finds = (mode >= TA_VISIT_FIND && mode <= TA_VISIT_FINDLASTINDEX) || mode == TA_VISIT_FROM;
            const ta_binary64 arguments[3] = {locals[TA_VISIT_LIST], {.number = k}, locals[TA_VISIT_LIST]};
            uint32_t native = finds ? TA_NATIVE_STATIC_REFLECT_GET : TA_NATIVE_STATIC_REFLECT_HAS;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, native), ta_pack_value(TA_VOID, 0),
                arguments, finds ? 3 : 2, ta_visit_step(mode, finds ? TA_VISIT_GOT : TA_VISIT_HAS)});
        } else {
            ta_visit_element element = ta_visit_read(state, locals[TA_VISIT_LIST], k);
            /* The find methods and from Get every index (23.1.3.9 to .12, 23.2.2.1): a hole is undefined. */
            if (!element.present && !((mode >= TA_VISIT_FIND && mode <= TA_VISIT_FINDLASTINDEX) || mode == TA_VISIT_FROM)) {
                locals[TA_VISIT_INDEX].number += reverse ? -1 : 1;
                continue;
            }
            if (element.present && ta_tag_kind(element.raw) == TA_ACCESSOR) {
                ta_accessor_descriptor pair;
                if (!ta_accessor_pair(state, element.raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (ta_callable(pair.get))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, locals[TA_VISIT_LIST], NULL, 0,
                        ta_visit_step(mode, TA_VISIT_GOT)});
            } else if (element.present) value.bits = element.raw;
        }
        if (copies) {
            ta_visit_store store = {value, false};
            if (!ta_visit_typed_set(state, &(ta_visit){driver, mode}, &store)) return false;
            if (store.requested) return true;
            locals[TA_VISIT_INDEX].number += 1;
            continue;
        }
        locals[TA_VISIT_VALUE] = value;
        return ta_visit_call(state, driver, mode);
    }
}

/* CreateDataPropertyOrThrow(A, targetIndex, value) for flatMap's A (ta_visit_put). */
static bool ta_flat_append(ta_tinyscript_executor *state, const ta_frame *driver, ta_binary64 value)
{
    return ta_visit_put(state, &(ta_visit_definition){driver->locals[TA_VISIT_RESULT], 0, value, true});
}

static ta_binary64 ta_flat_field(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    const ta_array *flat = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_VISIT_VALUE]));
    return (ta_binary64){.bits = flat ? ta_array_element(state, flat, field) : ta_tag_prefix(TA_VOID)};
}

static bool ta_flat_set_index(ta_tinyscript_executor *state, const ta_frame *driver, double index)
{
    if (!ta_push_slot(state, driver->locals[TA_VISIT_VALUE]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, TA_FLAT_INDEX)) ||
        !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* The mapped value is flattened: on with the next element of A's source. */
static bool ta_flat_done(ta_tinyscript_executor *state, ta_frame *driver)
{
    driver->locals[TA_VISIT_VALUE] = ta_pack_value(TA_VOID, 0);
    driver->locals[TA_VISIT_INDEX].number += 1;
    return ta_visit_next(state, driver, TA_VISIT_FLATMAP);
}

static bool ta_flat_trap(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 trap);
static bool ta_iterate_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth);

/* From the flattening's next index: an array's present elements appended (an index getter's Get a
 * request), a proxy's after its has trap (ta_flat_trap) through Reflect.get; past its length, done. */
static bool ta_flat_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 source = ta_flat_field(state, driver, TA_FLAT_SOURCE);
    double length = ta_flat_field(state, driver, TA_FLAT_LENGTH).number;
    bool proxy = ta_proxy_object(state, source) != NULL;
    for (unsigned visited = 0;; ++visited) {
        double index = ta_flat_field(state, driver, TA_FLAT_INDEX).number;
        if (index >= length) return ta_flat_done(state, driver);
        if (visited == TA_VISIT_SKIP) { /* This step's share: the run loop resumes the flattening. */
            ta_driver_continue(driver, ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_NEXT));
            return true;
        }
        if (proxy) { /* HasProperty: the handler's has trap, read here. */
            ta_binary64 handler = ta_proxy_object(state, source)->value.proxy.handler, trap;
            if (ta_tag_kind(handler.bits) == TA_NULL)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot perform 'has' on a proxy that has been revoked");
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){handler,
                ta_pack_value(TA_STRING, TA_NATIVE_NAME_REFERENCE + TA_NATIVE_SET_HAS), ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_TRAP), &trap});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_flat_trap(state, driver, trap);
        }
        if (!ta_flat_set_index(state, driver, index + 1)) return false;
        ta_visit_element element = ta_visit_read(state, source, index);
        if (!element.present) continue;
        ta_binary64 value = {.bits = element.raw};
        if (ta_tag_kind(element.raw) == TA_ACCESSOR) {
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, element.raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_callable(pair.get))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, source, NULL, 0,
                    ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_GOT)});
            value = ta_pack_value(TA_VOID, 0);
        }
        if (!ta_flat_append(state, driver, value)) return false;
    }
}

/* A proxy's HasProperty answered: the element at the index is read (Reflect.get through its get
 * trap, a request) when present; the index moves on either way. */
static bool ta_flat_has(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 answer)
{
    double index = ta_flat_field(state, driver, TA_FLAT_INDEX).number;
    bool present;
    if (!ta_iterate_truth(state, answer, &present) || !ta_flat_set_index(state, driver, index + 1)) return false;
    if (!present) return ta_flat_next(state, driver);
    ta_binary64 value;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){ta_flat_field(state, driver, TA_FLAT_SOURCE),
        ta_pack_value(TA_NUMBER, index), ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_GOT), &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_flat_append(state, driver, value) && ta_flat_next(state, driver);
}

/* The has trap read from a proxy's handler: called with the target and the index as a String, a
 * request (its invariants against the target are not checked); with none, the target's
 * HasProperty in C, or Reflect.has (a request) of a target that is a proxy too. */
static bool ta_flat_trap(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 trap)
{
    const ta_object *proxy = ta_proxy_object(state, ta_flat_field(state, driver, TA_FLAT_SOURCE));
    if (!proxy) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    ta_binary64 target = proxy->value.proxy.target, handler = proxy->value.proxy.handler;
    double index = ta_flat_field(state, driver, TA_FLAT_INDEX).number;
    uint8_t kind = ta_tag_kind(trap.bits);
    bool nested = (kind == TA_VOID || kind == TA_NULL) && ta_proxy_object(state, target);
    if ((kind == TA_VOID || kind == TA_NULL) && !nested)
        return ta_flat_has(state, driver, ta_pack_value(TA_BOOLEAN, ta_visit_read(state, target, index).present));
    if (!nested && !ta_callable(trap)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The proxy's has trap is not a function");
    if (!ta_value_string(state, ta_pack_value(TA_NUMBER, index))) return false;
    const ta_binary64 arguments[2] = {target, ta_pack_value(TA_STRING, ta_pop(state))};
    /* A target that is a proxy too answers Reflect.has through its own traps, a request. */
    return ta_driver_call(state, driver, &(ta_driver_call_spec){nested ? ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_HAS) : trap,
        nested ? ta_pack_value(TA_VOID, 0) : handler, arguments, 2, ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_HAS)});
}

/* The flattening of source, an array of length elements, starts at its index 0. */
typedef struct { ta_binary64 source; double length; } ta_flat_source;

static bool ta_flat_begin(ta_tinyscript_executor *state, ta_frame *driver, ta_flat_source flat)
{
    const ta_binary64 fields[TA_FLAT_FIELDS] = {flat.source, ta_pack_value(TA_NUMBER, 0), ta_pack_value(TA_NUMBER, flat.length)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){fields, TA_FLAT_FIELDS}, false)) return false;
    driver->locals[TA_VISIT_VALUE] = ta_pop_slot(state);
    return ta_flat_next(state, driver);
}

/* ToLength of a proxy's length, a primitive here (an object's ToNumber was a request). */
static bool ta_flat_length(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 length)
{
    if (ta_object_type(ta_tag_kind(length.bits)))
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
            ta_pack_value(TA_VOID, 0), &length, 1, ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_NUMBER)});
    if (!ta_push_slot(state, length) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    double number = ta_pop_slot(state).number;
    number = number > 0 ? (number >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)number) : 0; /* NaN is 0. */
    return ta_flat_begin(state, driver, (ta_flat_source){driver->locals[TA_VISIT_VALUE], number});
}

/* FlattenIntoArray(A, source, sourceLen, targetIndex, 1) of the mapped value: an array spread one
 * level (a short dense one copied at once), anything else appended as it is. */
static bool ta_flat_mapped(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 mapped)
{
    uint8_t kind = ta_tag_kind(mapped.bits);
    if (ta_object_type(kind) && ta_proxy_object(state, mapped)) { /* IsArray of a proxy: its target's, or a revoked one's TypeError. */
        driver->locals[TA_VISIT_VALUE] = mapped;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_ARRAY_ISARRAY),
            ta_pack_value(TA_VOID, 0), &mapped, 1, ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_ISARRAY)});
    }
    if (kind != TA_ARRAY) {
        if (!ta_flat_append(state, driver, mapped)) return false;
        driver->locals[TA_VISIT_INDEX].number += 1;
        return ta_visit_next(state, driver, TA_VISIT_FLATMAP);
    }
    const ta_array *inner = ta_array_at(state, ta_unpack_scalar(mapped));
    if (!inner) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t length = inner->length;
    if (inner->elements.dense && !inner->has_own_accessors && inner->elements.size >= length && length <= TA_VISIT_SKIP) {
        for (uint32_t index = 0; index < length; ++index) {
            inner = ta_array_at(state, ta_unpack_scalar(mapped));
            if (!inner || !ta_flat_append(state, driver, (ta_binary64){.bits = inner->elements.values[index]})) return inner ? false :
                ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        }
        driver->locals[TA_VISIT_INDEX].number += 1;
        return ta_visit_next(state, driver, TA_VISIT_FLATMAP);
    }
    return ta_flat_begin(state, driver, (ta_flat_source){mapped, length});
}

/* A step of the flattening: what its request returned. */
static bool ta_flat_step(ta_tinyscript_executor *state, ta_frame *driver, const ta_visit_outcome *outcome)
{
    ta_binary64 value = outcome->value;
    switch (outcome->phase) {
        case TA_VISIT_FLAT_ISARRAY: {
            ta_binary64 source = driver->locals[TA_VISIT_VALUE];
            if (ta_tag_kind(value.bits) != TA_BOOLEAN || ta_unpack_scalar(value) == 0) {
                if (!ta_flat_append(state, driver, source)) return false;
                return ta_flat_done(state, driver);
            }
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){source, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                ta_visit_step(TA_VISIT_FLATMAP, TA_VISIT_FLAT_LENGTH), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_flat_length(state, driver, value);
        }
        case TA_VISIT_FLAT_LENGTH: case TA_VISIT_FLAT_NUMBER: return ta_flat_length(state, driver, value);
        case TA_VISIT_FLAT_TRAP: return ta_flat_trap(state, driver, value);
        case TA_VISIT_FLAT_HAS: return ta_flat_has(state, driver, value);
        case TA_VISIT_FLAT_GOT:
            if (!ta_flat_append(state, driver, value)) return false;
        /* fall through */
        default: return ta_flat_next(state, driver); /* TA_VISIT_FLAT_NEXT */
    }
}

/* The callback returned value for the element at k. */
static bool ta_visit_called(ta_tinyscript_executor *state, const ta_visit *visit, ta_binary64 value)
{
    ta_frame *driver = visit->driver;
    unsigned mode = visit->mode;
    ta_binary64 *locals = driver->locals;
    bool truth = false;
    if (mode == TA_VISIT_COLLECTION) return ta_visit_entry(state, driver); /* Its cursor moved past the entry already. */
    if (mode == TA_VISIT_COMPUTE)
        return ta_compute_store(state, &(ta_map_entry){locals[TA_VISIT_RESULT], locals[TA_VISIT_VALUE], value}) &&
            ta_driver_return(state, driver, value);
    if (mode == TA_VISIT_FLATMAP) return ta_flat_mapped(state, driver, value);
    if (mode != TA_VISIT_FOREACH && mode != TA_VISIT_MAP && mode != TA_VISIT_FROM && mode != TA_VISIT_PARAMS && !ta_visit_reduces(mode)) {
        if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
        truth = ta_pop(state) != 0;
    }
    switch (mode) {
        case TA_VISIT_MAP: /* CreateDataPropertyOrThrow(A, k, mappedValue), or a typed array's Set(A, k, mappedValue, true). */
            if (ta_visit_typed(state, driver)) {
                ta_visit_store store = {value, false};
                if (!ta_visit_typed_set(state, visit, &store)) return false;
                if (store.requested) return true;
                break;
            }
            if (!ta_visit_put(state, &(ta_visit_definition){locals[TA_VISIT_RESULT], locals[TA_VISIT_INDEX].number, value, false})) return false;
            break;
        case TA_VISIT_FILTER:
            if (truth && !ta_visit_put(state, &(ta_visit_definition){locals[TA_VISIT_RESULT], 0, locals[TA_VISIT_VALUE], true})) return false;
            break;
        case TA_VISIT_SOME: if (truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1)); break;
        case TA_VISIT_EVERY: if (!truth) return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0)); break;
        case TA_VISIT_FIND: case TA_VISIT_FINDLAST: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_VALUE]); break;
        case TA_VISIT_FINDINDEX: case TA_VISIT_FINDLASTINDEX: if (truth) return ta_driver_return(state, driver, locals[TA_VISIT_INDEX]); break;
        case TA_VISIT_REDUCE: case TA_VISIT_REDUCERIGHT: locals[TA_VISIT_ACCUMULATOR] = value; break;
        case TA_VISIT_FROM: { /* Set(targetObj, Pk, mappedValue, true). */
            ta_visit_store store = {value, false};
            if (!ta_visit_typed_set(state, visit, &store)) return false;
            if (store.requested) return true;
            break;
        }
        default: break;
    }
    locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
    return ta_visit_next(state, driver, mode);
}

static bool ta_visit_length(ta_tinyscript_executor *state, ta_binary64 list, double *length);

/* Whether an array's iteration reads its elements in order as the array-like path does: a dense
 * array or a typed array whose @@iterator and %ArrayIteratorPrototype%.next are the intrinsic ones. */
bool ta_visit_plain_iteration(const ta_tinyscript_executor *state, ta_binary64 source, ta_binary64 method)
{
    if (ta_byte_array_at(state, source)) {
        if (method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_TYPEDARRAY_VALUES).bits) return false;
    } else {
        if (ta_tag_kind(source.bits) != TA_ARRAY || method.bits != ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_VALUES).bits) return false;
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(source));
        if (!array || !array->elements.dense || array->length != array->elements.size) return false;
    }
    uint32_t species = ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_SPECIES);
    if (!species) return true;
    const ta_record *prototype = ta_record_at(state, species);
    ta_key next = ta_fixed_key(TA_FIELD_NEXT);
    uint64_t found = 0;
    return prototype && ta_record_own(prototype, &next, &found) && found == ta_pack_value(TA_NATIVE, TA_NATIVE_ARRAY_ITERATOR_NEXT).bits;
}

/* %TypedArray%.from's steps before its loop (23.2.2.1): GetMethod(source, @@iterator); with one,
 * IteratorToList on the iteration driver, a request; without, the source as an array-like object.
 * Then the target, made by the constructor (ta_visit_create), and the loop. */
static bool ta_visit_from(ta_tinyscript_executor *state, const ta_visit *visit, const ta_visit_outcome *outcome)
{
    ta_frame *driver = visit->driver;
    ta_binary64 *locals = driver->locals, value = outcome->value;
    switch (outcome->phase) {
        case TA_VISIT_FROM_START: {
            uint8_t kind = ta_tag_kind(locals[TA_VISIT_LIST].bits);
            if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "from requires an array-like or iterable");
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_VISIT_LIST], ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                ta_visit_step(visit->mode, TA_VISIT_FROM_METHOD), &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        }
        /* fall through */
        case TA_VISIT_FROM_METHOD: {
            uint8_t kind = ta_tag_kind(value.bits);
            ta_binary64 source = locals[TA_VISIT_LIST];
            if (kind != TA_VOID && kind != TA_NULL && !ta_visit_plain_iteration(state, source, value)) {
                if (!ta_callable(value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Symbol.iterator is not a function");
                ta_driver_await(driver, ta_visit_step(visit->mode, TA_VISIT_COLLECTED));
                return ta_iterate_start(state, &(ta_iterate_request){.iterable = source, .method = value, .target = ta_pack_value(TA_VOID, 0),
                    .prototype = ta_pack_value(TA_VOID, 0), .mode = TA_ITERATE_COLLECT});
            }
            /* An array-like object (or an array whose iteration reads it in order): ToObject, then its length. */
            if (!ta_object_type(ta_tag_kind(source.bits))) {
                if (!ta_box_object(state, source, TA_BOX_TO_OBJECT)) return false;
                locals[TA_VISIT_LIST] = source = ta_pop_slot(state);
            }
            double length;
            if (!ta_visit_length(state, source, &length)) return false;
            if (length < 0) length = ta_typed_length(state, source);
            if (length < 0) { /* A getter or an object: LengthOfArrayLike's Get, then its ToLength. */
                ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){source, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                    ta_visit_step(visit->mode, TA_VISIT_FROM_LENGTH), &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                return ta_visit_from(state, visit, &(ta_visit_outcome){TA_VISIT_FROM_LENGTH, value});
            }
            locals[TA_VISIT_LENGTH] = (ta_binary64){.number = length};
            return ta_visit_create(state, visit);
        }
        case TA_VISIT_FROM_LENGTH: { /* ToLength (7.1.20): an object's ToNumber a request of Number. */
            if (ta_object_type(ta_tag_kind(value.bits)))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                    ta_pack_value(TA_VOID, 0), &value, 1, ta_visit_step(visit->mode, TA_VISIT_FROM_LENGTH)});
            if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_NUMERIC_PLUS)) return false;
            double n = ta_pop(state);
            locals[TA_VISIT_LENGTH] = (ta_binary64){.number = !(n > 0) ? 0 : n > 9007199254740991.0 ? 9007199254740991.0 :
                ta_round_integral(TA_OP_F64_TRUNC, n)};
            return ta_visit_create(state, visit);
        }
        default: { /* TA_VISIT_COLLECTED */
            const ta_array *list = ta_array_at(state, ta_unpack_scalar(value));
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            locals[TA_VISIT_LIST] = value;
            locals[TA_VISIT_LENGTH] = (ta_binary64){.number = list->length};
            return ta_visit_create(state, visit);
        }
    }
}

bool ta_visit_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_VISIT_PHASES, phase = input->step % TA_VISIT_PHASES;
    if (mode == 0 || mode >= TA_VISIT_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase == TA_VISIT_GOT) {
        driver->locals[TA_VISIT_VALUE] = input->value;
        return ta_visit_call(state, driver, mode);
    }
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase == TA_VISIT_CALLED)
        return ta_visit_called(state, &(ta_visit){driver, mode}, input->value);
    if (phase == TA_VISIT_STORED) { /* TYPEDARRAY_SET_ELEMENT answered: the next element. */
        driver->locals[TA_VISIT_INDEX].number += ta_visit_reverse(mode) ? -1 : 1;
        return ta_visit_next(state, driver, mode);
    }
    if (phase >= TA_VISIT_LENGTH_READ) return ta_visit_generic(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
    if (phase >= TA_VISIT_ARRAY_CREATE) return ta_array_species(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
    if (mode == TA_VISIT_FLATMAP && phase >= TA_VISIT_FLAT_ISARRAY)
        return ta_flat_step(state, driver, &(ta_visit_outcome){phase, input->value});
    if (mode == TA_VISIT_FROM && phase >= TA_VISIT_FROM_START)
        return ta_visit_from(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
    if (phase == TA_VISIT_CREATE) return ta_visit_create(state, &(ta_visit){driver, mode});
    if (input->how == TA_DRIVER_INPUT_RETURNED && phase >= TA_VISIT_CONSTRUCTOR)
        return ta_visit_species(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
    return ta_visit_next(state, driver, mode);
}

/* LengthOfArrayLike(O) when C reads it with no guest code: an array's length, or an ordinary object's
 * length that is a data property holding a primitive (ToLength of ToNumber). -1 in *length for a
 * receiver the guest visitor takes: a Proxy, a typed array, a String object, a function, a length
 * that is a getter or an object (its ToPrimitive is guest code). Nothing observable happens before. */
static bool ta_visit_length(ta_tinyscript_executor *state, ta_binary64 list, double *length)
{
    *length = -1;
    uint8_t kind = ta_tag_kind(list.bits);
    if (kind == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        *length = array->length;
        return true;
    }
    const ta_record *record = kind == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(list)) : NULL;
    if (!record || record->indices != TA_INDICES_NONE || ta_proxy_object(state, list)) return true;
    ta_key key = ta_fixed_key(TA_FIELD_LENGTH);
    uint64_t raw = ta_pack_value(TA_VOID, 0).bits;
    ta_chain_lookup(state, (ta_key_query){list, &key}, &raw);
    uint8_t found = ta_tag_kind(raw);
    if (found == TA_ACCESSOR || found == 0 || ta_object_type(found)) return true;
    if (!ta_push_slot(state, (ta_binary64){.bits = raw}) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
    double n = ta_pop(state);
    *length = !(n >= 1) ? 0 : n >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)n;
    return true;
}

unsigned ta_visit_typed_mode(uint32_t id)
{
    switch (id) {
        case TA_NATIVE_PROTO_TYPEDARRAY_FOREACH: return TA_VISIT_FOREACH;
        case TA_NATIVE_PROTO_TYPEDARRAY_MAP: return TA_VISIT_MAP;
        case TA_NATIVE_PROTO_TYPEDARRAY_FILTER: return TA_VISIT_FILTER;
        case TA_NATIVE_PROTO_TYPEDARRAY_SOME: return TA_VISIT_SOME;
        case TA_NATIVE_PROTO_TYPEDARRAY_EVERY: return TA_VISIT_EVERY;
        case TA_NATIVE_PROTO_TYPEDARRAY_FIND: return TA_VISIT_FIND;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDLAST: return TA_VISIT_FINDLAST;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDINDEX: return TA_VISIT_FINDINDEX;
        case TA_NATIVE_PROTO_TYPEDARRAY_FINDLASTINDEX: return TA_VISIT_FINDLASTINDEX;
        case TA_NATIVE_PROTO_TYPEDARRAY_REDUCE: return TA_VISIT_REDUCE;
        case TA_NATIVE_PROTO_TYPEDARRAY_REDUCERIGHT: return TA_VISIT_REDUCERIGHT;
        default: return 0;
    }
}

bool ta_visit_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    *started = false;
    unsigned mode = request->mode;
    ta_binary64 list = request->list;
    if (mode == 0 || mode >= TA_VISIT_MODES) return true;
    state->hot.visit_bailed = NULL; /* Each visit tries its callback's fast run again (ta_visit_fast). */
    double length;
    bool species = false;
    if (request->typed) {
        /* ValidateTypedArray (23.2.4.4), then len: a TypeError for another value or a detached buffer. */
        length = ta_typed_length(state, list);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, list)) return ta_detached_error(state);
    } else {
        if (!ta_visit_length(state, list, &length)) return false;
        if (length < 0) {
            /* LengthOfArrayLike as steps, before the callback's check (ta_visit_generic), on the kind
             * that marks an Array method's visit: a typed receiver is then read as an array-like,
             * with HasProperty, not as %TypedArray%'s methods read it (ta_visit_typed). */
            state->hot.value_count = request->base;
            bool reduces = ta_visit_reduces(mode);
            ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
            ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
                [TA_VISIT_LIST - 1] = list, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = request->option,
                [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0},
                [TA_VISIT_RESULT - 1] = reduces ? (ta_binary64){.number = request->provided} : undefined, [TA_VISIT_VALUE - 1] = undefined,
            };
            if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT_ARRAYLIKE, .operands = operands,
                    .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
            ta_driver_continue(ta_frame_top(state), ta_visit_step(mode, TA_VISIT_LENGTH_READ));
            *started = true;
            return true;
        }
        /* A species other than plainly %Array%'s is ArraySpeciesCreate's steps (ta_array_species). */
        species = (mode == TA_VISIT_MAP || mode == TA_VISIT_FILTER || mode == TA_VISIT_FLATMAP) && !ta_default_array_species(state, list);
    }
    state->hot.value_count = request->base;
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "Value is not callable");
    /* ArrayCreate(len) of a map past 2^32 - 1 elements. */
    if (!request->typed && !species && mode == TA_VISIT_MAP && length > 4294967295.0)
        return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    ta_binary64 result = ta_pack_value(TA_VOID, 0), accumulator = request->option, accumulated = {.number = request->provided};
    /* A typed array's map makes its result by TypedArraySpeciesCreate first; filter keeps its
     * elements in an array, for the one it makes at the end. */
    if (!species && (mode == TA_VISIT_FILTER || mode == TA_VISIT_FLATMAP || (mode == TA_VISIT_MAP && !request->typed))) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        result = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    bool reduces = ta_visit_reduces(mode);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = list, [TA_VISIT_CALLBACK - 1] = request->callback,
        [TA_VISIT_THIS - 1] = reduces ? accumulator : request->option, [TA_VISIT_LENGTH - 1] = {.number = length},
        [TA_VISIT_INDEX - 1] = {.number = ta_visit_reverse(mode) ? length - 1 : 0},
        [TA_VISIT_RESULT - 1] = reduces ? accumulated : result, [TA_VISIT_VALUE - 1] = ta_pack_value(TA_VOID, 0),
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    unsigned phase = species ? TA_VISIT_ARRAY_CREATE : request->typed && mode == TA_VISIT_MAP ? TA_VISIT_CREATE : TA_VISIT_NEXT;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(mode, phase));
    *started = true;
    return true;
}

/* ---- The iteration driver, TA_DRIVER_ITERATE (docs/native-drivers.md) ----
 *
 * GetIterator, IteratorStepValue and IteratorClose (7.4) as driver steps, for a built-in that takes
 * an iterable: IteratorToList (COLLECT, which returns an array of the values, TYPED, which makes
 * a typed array of them, and PARAMS, which makes a URLSearchParams of them), and AddEntriesFromIterable
 * and its Set form (MAP and SET, which call the adder per value and close the iterator when the
 * adder or an entry's read throws); Iterator.prototype's methods on an iterator record
 * (GetIteratorDirect): forEach, some, every, find and reduce, which call the callback per value,
 * toArray (COLLECT), and map, filter, take, drop and flatMap, which make an iterator helper
 * (HELPER_MAKE) whose next and return run in the HELPER_* modes. Each value costs at least the next
 * method's call, a request, so no step loops over the iterable in C.
 *
 * The frame's operands: the iterable, then the iterator; the next method (before the start, an
 * iterator method already read); the target (the list, the collection, the accumulator or answer of
 * a method, or the helper whose next or return runs); the adder (TYPED: the element type; a method:
 * its callback; HELPER_MAKE: the callback or the limit); the iteration result, then the entry or the
 * value; the entry's key (TYPED: the prototype; a method: its counter; HELPER_MAKE: the helper's
 * kind); the exception an IteratorClose rethrows. */
enum { TA_ITERATE_SOURCE = 1, TA_ITERATE_NEXT, TA_ITERATE_TARGET, TA_ITERATE_ADDER, TA_ITERATE_VALUE, TA_ITERATE_KEY, TA_ITERATE_THROWN };
enum { TA_ITERATE_TYPE = TA_ITERATE_ADDER, TA_ITERATE_PROTOTYPE = TA_ITERATE_KEY, TA_ITERATE_CALLBACK = TA_ITERATE_ADDER,
       TA_ITERATE_COUNTER = TA_ITERATE_KEY, TA_ITERATE_HELPER = TA_ITERATE_TARGET };
/* A phase: the adder's read (SET and MAP) and its value; the iterator method's read, the method,
 * the iterator, the next method, the next call, its result, done, value, an entry's key and value,
 * the callback's result; IteratorClose with a throw completion (its return method and its call);
 * an argument refused, which closes the iterator with its error; IteratorClose with a normal
 * completion (the read of return, the method, its result); a helper's next or return entered; a
 * flatMap's inner iterator: its @@iterator, the iterator, its next method, the next call, its
 * result, done, value, and its close (the read of return, the method, its result); Array.from's
 * steps; a group key's String conversion; join's separator conversion, its answer, and a value's
 * conversion; take's and drop's limit converted, and its answer. */
enum {
    TA_ITERATE_ADDER_READ, TA_ITERATE_ADDER_GOT, TA_ITERATE_START, TA_ITERATE_METHOD, TA_ITERATE_ITERATOR, TA_ITERATE_NEXT_METHOD,
    TA_ITERATE_STEP, TA_ITERATE_RESULT, TA_ITERATE_DONE, TA_ITERATE_VALUE_GOT, TA_ITERATE_ENTRY_KEY, TA_ITERATE_ENTRY_VALUE,
    TA_ITERATE_ADDED, TA_ITERATE_CLOSE_METHOD, TA_ITERATE_CLOSED, TA_ITERATE_REFUSED, TA_ITERATE_RETURN, TA_ITERATE_RETURN_METHOD,
    TA_ITERATE_RETURNED, TA_ITERATE_ENTER, TA_ITERATE_FLAT_METHOD, TA_ITERATE_FLAT_ITERATOR, TA_ITERATE_FLAT_NEXT_METHOD,
    TA_ITERATE_FLAT_STEP, TA_ITERATE_FLAT_RESULT, TA_ITERATE_FLAT_DONE, TA_ITERATE_FLAT_VALUE, TA_ITERATE_FLAT_CLOSE,
    TA_ITERATE_FLAT_CLOSE_METHOD, TA_ITERATE_FLAT_CLOSED, TA_ITERATE_CONCAT_ITEM, TA_ITERATE_AF_MADE, TA_ITERATE_AF_LIKE,
    TA_ITERATE_AF_LIKE_LENGTH, TA_ITERATE_AF_LIKE_MADE, TA_ITERATE_AF_LIKE_GET, TA_ITERATE_AF_LIKE_GOT, TA_ITERATE_AF_LIKE_MAPPED,
    TA_ITERATE_AF_LENGTH, TA_ITERATE_AF_LENGTH_SET, TA_ITERATE_GROUP_KEYED, TA_ITERATE_AF_NATIVE, TA_ITERATE_NATIVE_STEP,
    TA_ITERATE_JOIN_CONVERT, TA_ITERATE_JOIN_SEPARATOR, TA_ITERATE_JOIN_VALUE, TA_ITERATE_LIMIT,
    TA_ITERATE_CONCAT_PREP, TA_ITERATE_CONCAT_GOT, TA_ITERATE_TYPED_FILLED,
    TA_ITERATE_PHASES = 50
};

static uint32_t ta_iterate_step(unsigned mode, unsigned phase)
{
    return mode * TA_ITERATE_PHASES + phase;
}

ta_driver_got ta_driver_get(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_read *read)
{
    ta_binary64 *value = read->value;
    ta_binary64 object = read->object;
    uint8_t kind = ta_tag_kind(object.bits);
    bool plain = kind == TA_ARRAY || kind == TA_ITERATOR || ta_callable(object) ||
        (kind == TA_RECORD && !ta_byte_array_at(state, object));
    if (!plain || ta_proxy_object(state, object)) {
        /* Reflect.get(ToObject(object), key, object): a proxy's trap, an exotic object's own properties. */
        ta_binary64 target = object;
        if (!ta_object_type(kind)) {
            if (!ta_box_object(state, object, TA_BOX_TO_OBJECT)) return TA_DRIVER_GET_FAILED;
            target = ta_pop_slot(state);
        }
        const ta_binary64 arguments[3] = {target, read->key, object};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, read->step}) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    }
    ta_key key;
    if (!ta_property_key(state, read->key, &key)) return TA_DRIVER_GET_FAILED;
    uint64_t raw = ta_tag_prefix(TA_VOID);
    ta_chain_lookup(state, (ta_key_query){object, &key}, &raw);
    if (__builtin_expect(raw == ta_proxy_on_chain(), 0)) { /* A Proxy on the chain: Reflect.get runs its trap. */
        const ta_binary64 arguments[3] = {object, read->key, object};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
            ta_pack_value(TA_VOID, 0), arguments, 3, read->step}) ? TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
    }
    if (ta_tag_kind(raw) == TA_ACCESSOR) {
        ta_accessor_descriptor pair;
        if (!ta_accessor_pair(state, raw, &pair)) {
            ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            return TA_DRIVER_GET_FAILED;
        }
        if (ta_callable(pair.get))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, object, NULL, 0, read->step}) ?
                TA_DRIVER_GET_REQUESTED : TA_DRIVER_GET_FAILED;
        raw = ta_tag_prefix(TA_VOID);
    }
    value->bits = raw;
    return TA_DRIVER_GET_VALUE;
}

/* Where the iteration goes on: its mode, the phase, and the value the phase takes. */
typedef struct { unsigned mode, phase; ta_binary64 value; } ta_iterate_at;

static ta_binary64 ta_iterate_key(int32_t reference)
{
    return ta_pack_value(TA_STRING, reference);
}

static ta_binary64 ta_iterate_number(double number)
{
    return (ta_binary64){.number = number};
}

/* The state of the helper whose next or return runs. */
static uint64_t *ta_iterate_slots(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_iterator_helper_slots(state, driver->locals[TA_ITERATE_HELPER]);
}

/* A helper's next or return that throws leaves the helper completed. */
static void ta_iterate_complete(ta_tinyscript_executor *state, const ta_frame *driver, unsigned mode)
{
    if (mode < TA_ITERATE_HELPER_MAP) return;
    uint64_t *slots = ta_iterate_slots(state, driver);
    if (slots) slots[TA_HELPER_STATE] = ta_iterate_number(TA_HELPER_COMPLETED).bits;
}

static bool ta_iterate_throw(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_at *at)
{
    ta_iterate_complete(state, driver, at->mode);
    return ta_driver_throw(state, driver, at->value);
}

/* A helper's next or return answers { value, done }: the helper suspended, or completed when done. */
typedef struct { ta_binary64 value; bool done; } ta_iterate_yielded;

static bool ta_iterate_yield(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_yielded yielded)
{
    uint64_t *slots = ta_iterate_slots(state, driver);
    if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    slots[TA_HELPER_STATE] = ta_iterate_number(yielded.done ? TA_HELPER_COMPLETED : TA_HELPER_SUSPENDED_YIELD).bits;
    if (!ta_iteration_result(state, yielded.value, yielded.done)) return false;
    return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
}

bool ta_iterate_error_value(ta_tinyscript_executor *state, const ta_iterate_error *error, ta_binary64 *value)
{
    if (!ta_ascii_value(state, ta_text(error->message))) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_push(state, error->kind) || !ta_push_slot(state, text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_error_operation(state, TA_INTRINSIC_ERROR_NEW)) return false;
    *value = ta_pack_value(TA_RECORD, ta_pop(state));
    return true;
}

/* IteratorClose with a throw completion (7.4.11): the iterator's return is read and called, what
 * either throws is dropped, and the exception is thrown. */
static bool ta_iterate_close(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_at *at)
{
    driver->locals[TA_ITERATE_THROWN] = at->value;
    if (ta_tag_kind(driver->locals[TA_ITERATE_SOURCE].bits) == TA_VOID) /* Iterator.concat's helper has no underlying iterator. */
        return ta_iterate_throw(state, driver, &(ta_iterate_at){at->mode, at->phase, at->value});
    ta_binary64 method;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_ITERATE_SOURCE],
        ta_iterate_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN), ta_iterate_step(at->mode, TA_ITERATE_CLOSE_METHOD), &method});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    if (!ta_callable(method)) return ta_iterate_throw(state, driver, &(ta_iterate_at){at->mode, at->phase, driver->locals[TA_ITERATE_THROWN]});
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, driver->locals[TA_ITERATE_SOURCE], NULL, 0,
        ta_iterate_step(at->mode, TA_ITERATE_CLOSED)});
}

/* An error made as a value, for the iterator's close to rethrow. */
typedef struct { unsigned mode; ta_iterate_error error; } ta_iterate_fault;

static bool ta_iterate_close_error(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_fault *fault)
{
    ta_binary64 value;
    if (!ta_iterate_error_value(state, &fault->error, &value)) return false;
    return ta_iterate_close(state, driver, &(ta_iterate_at){fault->mode, TA_ITERATE_CLOSE_METHOD, value});
}

/* take's and drop's limit after ToNumber: its ToIntegerOrInfinity, or the RangeError's message for NaN,
 * a negative limit or one past 2^53 - 1. */
static const char *ta_iterate_limit(double number, double *integer)
{
    *integer = number != number ? -1 : ta_round_integral(TA_OP_F64_TRUNC, number) + 0.0;
    return *integer < 0 || (*integer > 9007199254740991.0 && *integer - *integer == 0) ? "The limit must be a number that is not negative" : NULL;
}

/* ToBoolean of a callback's result. */
static bool ta_iterate_truth(ta_tinyscript_executor *state, ta_binary64 value, bool *truth)
{
    if (!ta_push_slot(state, value) || !ta_value_test(state, TA_INTRINSIC_VALUE_TRUTH)) return false;
    *truth = ta_pop(state) != 0;
    return true;
}

/* The counter a method or a helper passes its callback, then counted up. */
static double ta_iterate_count(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    if (mode < TA_ITERATE_HELPER_MAP) return driver->locals[TA_ITERATE_COUNTER].number++;
    uint64_t *slots = ta_iterate_slots(state, driver);
    if (!slots) return 0;
    double counter = ((ta_binary64){.bits = slots[TA_HELPER_COUNTER]}).number;
    slots[TA_HELPER_COUNTER] = ta_iterate_number(counter + 1).bits;
    return counter;
}

static bool ta_iterate_on(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_at at);

/* Math.sumPrecise (21.3.2.34) as Shewchuk's exact summation over non-overlapping partials, as the
 * guest body did: the partials an internal array of numbers in the target operand, the overflow
 * count (multiples of 2^1024) in the key operand, the state below in the callback operand. */
enum { TA_SUM_PARTIALS = TA_ITERATE_TARGET, TA_SUM_OVERFLOW = TA_ITERATE_KEY, TA_SUM_STATE = TA_ITERATE_CALLBACK };
enum { TA_SUM_EMPTY, TA_SUM_FINITE, TA_SUM_NOT_A_NUMBER, TA_SUM_PLUS_INFINITY, TA_SUM_MINUS_INFINITY };
static const double ta_sum_half_max = 8.98846567431158e+307; /* 2^1023 */

static double ta_sum_magnitude(double value)
{
    return value < 0 ? -value : value;
}

static double ta_sum_partial(const ta_tinyscript_executor *state, const ta_array *partials, uint32_t index)
{
    return ((ta_binary64){.bits = ta_array_element(state, partials, index)}).number;
}

static bool ta_sum_store(ta_tinyscript_executor *state, ta_array *partials, const ta_map_pair *pair)
{
    return ta_array_put(state, partials, pair) || ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* One value into the partials: x + each partial as an exact (hi, lo), the nonzero los kept in order,
 * an overflow to infinity taken out as a multiple of 2^1024. */
static bool ta_sum_add(ta_tinyscript_executor *state, ta_frame *driver, double value)
{
    ta_binary64 *locals = driver->locals;
    unsigned sum = (unsigned)locals[TA_SUM_STATE].number;
    if (sum == TA_SUM_NOT_A_NUMBER) return true;
    if (value != value) sum = TA_SUM_NOT_A_NUMBER;
    else if (value - value != 0) /* An infinity. */
        sum = sum == (value > 0 ? TA_SUM_MINUS_INFINITY : TA_SUM_PLUS_INFINITY) ? TA_SUM_NOT_A_NUMBER :
            value > 0 ? TA_SUM_PLUS_INFINITY : TA_SUM_MINUS_INFINITY;
    else if (sum < TA_SUM_NOT_A_NUMBER && (value != 0 || 1 / value > 0)) { /* -0 adds nothing. */
        sum = TA_SUM_FINITE;
        ta_array *partials = ta_new_array_at(state, ta_unpack_scalar(locals[TA_SUM_PARTIALS]));
        if (!partials) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        uint32_t count = partials->length, used = 0;
        double x = value;
        for (uint32_t i = 0; i < count; ++i) {
            double y = ta_sum_partial(state, partials, i);
            if (ta_sum_magnitude(x) < ta_sum_magnitude(y)) { double swap = x; x = y; y = swap; }
            double hi = x + y, lo = y - (hi - x);
            if (hi - hi != 0) {
                double sign = hi > 0 ? 1 : -1;
                locals[TA_SUM_OVERFLOW].number += sign;
                x = (x - sign * ta_sum_half_max) - sign * ta_sum_half_max;
                if (ta_sum_magnitude(x) < ta_sum_magnitude(y)) { double swap = x; x = y; y = swap; }
                hi = x + y;
                lo = y - (hi - x);
            }
            if (lo != 0 && !ta_sum_store(state, partials, &(ta_map_pair){.key = ta_index_key(used++), .value = ta_iterate_number(lo).bits}))
                return false;
            x = hi;
        }
        if (x != 0 && !ta_sum_store(state, partials, &(ta_map_pair){.key = ta_index_key(used++), .value = ta_iterate_number(x).bits}))
            return false;
        ta_array_resize(partials, used); /* The partials past the kept ones dropped; none is permanent. */
    }
    locals[TA_SUM_STATE] = ta_iterate_number(sum);
    return true;
}

/* The partials' sum rounded once, with the overflow's multiples of 2^1024 in it. */
static bool ta_sum_result(ta_tinyscript_executor *state, const ta_frame *driver, double *result)
{
    const ta_binary64 *locals = driver->locals;
    unsigned sum = (unsigned)locals[TA_SUM_STATE].number;
    double infinity = ta_binary64_infinity();
    if (sum != TA_SUM_FINITE) {
        *result = sum == TA_SUM_NOT_A_NUMBER ? ta_binary64_nan() : sum == TA_SUM_PLUS_INFINITY ? infinity :
            sum == TA_SUM_MINUS_INFINITY ? -infinity : -0.0;
        return true;
    }
    const ta_array *partials = ta_array_at(state, ta_unpack_scalar(locals[TA_SUM_PARTIALS]));
    if (!partials) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    double overflow = locals[TA_SUM_OVERFLOW].number, hi = 0, lo = 0;
    int64_t n = (int64_t)partials->length - 1;
    double pending = 0; /* A lo the overflow's rounding gave back, read as the partial above n. */
    bool has_pending = false;
    if (overflow != 0) {
        double next = n >= 0 ? ta_sum_partial(state, partials, (uint32_t)n) : 0;
        --n;
        if (overflow > 1 || overflow < -1 || (overflow > 0 && next > 0) || (overflow < 0 && next < 0)) {
            *result = overflow > 0 ? infinity : -infinity;
            return true;
        }
        double big = overflow * ta_sum_half_max, half = next / 2;
        hi = big + half;
        lo = (half - (hi - big)) * 2;
        double below = n >= 0 ? ta_sum_partial(state, partials, (uint32_t)n) : 0;
        if (hi * 2 == infinity) {
            *result = hi == ta_sum_half_max && lo == -9.9792015476736e+291 && n >= 0 && below < 0 ? 1.7976931348623157e+308 : infinity;
            return true;
        }
        if (hi * 2 == -infinity) {
            *result = hi == -ta_sum_half_max && lo == 9.9792015476736e+291 && n >= 0 && below > 0 ? -1.7976931348623157e+308 : -infinity;
            return true;
        }
        if (lo != 0) { pending = lo; has_pending = true; lo = 0; }
        hi *= 2;
    }
    /* The partials from the top: partials[n] then lower, the pending lo first when there is one. */
    double partial_at_n = 0;
    for (;;) {
        double y;
        if (has_pending) { y = pending; has_pending = false; }
        else if (n >= 0) { y = ta_sum_partial(state, partials, (uint32_t)n); --n; }
        else break;
        double x = hi;
        hi = x + y;
        lo = y - (hi - x);
        if (lo != 0) break;
    }
    if (n >= 0) partial_at_n = ta_sum_partial(state, partials, (uint32_t)n);
    if (n >= 0 && ((lo < 0 && partial_at_n < 0) || (lo > 0 && partial_at_n > 0))) {
        double y = lo * 2, x = hi + y;
        if (y == x - hi) hi = x;
    }
    *result = hi;
    return true;
}

/* A value appended to an internal list: join's strings (undefined for undefined and null), a chunk
 * or a window. */
static bool ta_list_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, array->length)) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* A new array of a list's values from first on, then the value when append (windows' next buffer
 * and the arrays it yields), pushed. */
typedef struct { ta_binary64 list; double first; ta_binary64 value; bool append; } ta_list_copy;

static bool ta_list_copy_push(ta_tinyscript_executor *state, const ta_list_copy *copy)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 made = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, made)) return false; /* Kept on the stack while it fills. */
    for (double i = copy->first;; ++i) {
        const ta_array *list = ta_array_at(state, ta_unpack_scalar(copy->list));
        if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (i >= list->length) break;
        if (!ta_list_append(state, made, (ta_binary64){.bits = ta_array_element(state, list, i)})) return false;
    }
    return !copy->append || ta_list_append(state, made, copy->value);
}

/* The iterator is done: the list, the collection, a typed array or a URLSearchParams made of the
 * list, a method's answer, join's string, or a helper's last result. */
static bool ta_iterate_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0);
    if (mode == TA_ITERATE_HELPER_CHUNKS || mode == TA_ITERATE_HELPER_WINDOWS) {
        /* What is left of a chunk, or an undersized window with "allow-partial" (a negative size), is
         * yielded once; the buffer null says the iterator is exhausted, for the next next or return. */
        uint64_t *slots = ta_iterate_slots(state, driver);
        if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        ta_binary64 buffer = {.bits = slots[TA_HELPER_BUFFER]};
        const ta_array *list = ta_tag_kind(buffer.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(buffer)) : NULL;
        double size = ((ta_binary64){.bits = slots[TA_HELPER_CALLBACK]}).number;
        bool partial = list && list->length > 0 && (mode == TA_ITERATE_HELPER_CHUNKS || (size < 0 && list->length < -size));
        if (partial) {
            slots[TA_HELPER_BUFFER] = ta_pack_value(TA_NULL, 0).bits;
            locals[TA_ITERATE_VALUE] = buffer;
            return ta_iterate_yield(state, driver, (ta_iterate_yielded){buffer, false});
        }
    }
    if (mode >= TA_ITERATE_HELPER_MAP) return ta_iterate_yield(state, driver, (ta_iterate_yielded){undefined, true});
    switch (mode) {
        case TA_ITERATE_TYPED: {
            /* The values, each converted in turn: an object's conversion on the fill driver, awaited. */
            ta_typed_fill rest = {0};
            if (!ta_typed_from_list(state, &(ta_typed_list){locals[TA_ITERATE_TARGET], locals[TA_ITERATE_PROTOTYPE],
                    (uint8_t)locals[TA_ITERATE_TYPE].number, &rest})) return false;
            ta_binary64 made = ta_pop_slot(state);
            if (!rest.requested) return ta_driver_return(state, driver, made);
            ta_driver_await(driver, ta_iterate_step(mode, TA_ITERATE_TYPED_FILLED));
            return ta_typed_fill_start(state, &(ta_typed_fill_request){&rest, false});
        }
        case TA_ITERATE_PARAMS:
            /* new URLSearchParams(list), its new target kept in the prototype's slot. */
            if (!ta_url_construct(state, &(ta_web_call){TA_NATIVE_GLOBAL_URLSEARCHPARAMS, locals[TA_ITERATE_PROTOTYPE],
                    {&locals[TA_ITERATE_TARGET], 1}})) return false;
            return ta_driver_return(state, driver, ta_pop_slot(state));
        case TA_ITERATE_ARRAY_FROM: return ta_iterate_on(state, driver, (ta_iterate_at){mode, TA_ITERATE_AF_LENGTH, undefined});
        case TA_ITERATE_SUM: {
            double result;
            return ta_sum_result(state, driver, &result) && ta_driver_return(state, driver, ta_iterate_number(result));
        }
        case TA_ITERATE_JOIN: {
            /* The kept strings with the separator between, an undefined or null value adding nothing. */
            uint32_t first = ta_stack_depth(state);
            ta_join_levels levels = {0};
            for (double i = 0;; ++i) {
                const ta_array *list = ta_array_at(state, ta_unpack_scalar(locals[TA_ITERATE_TARGET]));
                if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (i >= list->length) break;
                ta_binary64 text = {.bits = ta_array_element(state, list, i)};
                uint32_t before = ta_stack_depth(state);
                if ((i > 0 && !ta_push(state, ta_unpack_scalar(locals[TA_ITERATE_CALLBACK]))) ||
                    (ta_tag_kind(text.bits) == TA_STRING && !ta_push(state, ta_unpack_scalar(text))) ||
                    !ta_join_levels_settle(state, &levels, ta_stack_depth(state) - before)) return false;
            }
            return ta_join_text_parts(state, first) && ta_driver_return(state, driver, ta_pop_slot(state));
        }
        case TA_ITERATE_LIST_FORMAT:
            return ta_intl_list_finish(state, &(ta_intl_list_result){locals[TA_ITERATE_KEY], locals[TA_ITERATE_TARGET],
                ta_unpack_scalar(locals[TA_ITERATE_ADDER]) != 0}) && ta_driver_return(state, driver, ta_pop_slot(state));
        case TA_ITERATE_FOREACH: case TA_ITERATE_FIND: return ta_driver_return(state, driver, undefined);
        case TA_ITERATE_SOME: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 0));
        case TA_ITERATE_EVERY: return ta_driver_return(state, driver, ta_pack_value(TA_BOOLEAN, 1));
        case TA_ITERATE_REDUCE:
            if (locals[TA_ITERATE_COUNTER].number < 0)
                return ta_language_error(state, TA_ERROR_TYPEERROR, "Reduce of empty iterator with no initial value");
            return ta_driver_return(state, driver, locals[TA_ITERATE_TARGET]);
        default: return ta_driver_return(state, driver, locals[TA_ITERATE_TARGET]);
    }
}

/* Array.from's parts, an array in the adder's slot: this (the constructor), the mapping function,
 * thisArg and an array-like's length. The element's index is the key's slot. */
enum { TA_FROM_CONSTRUCTOR, TA_FROM_MAPFN, TA_FROM_THIS, TA_FROM_LENGTH, TA_FROM_PARTS };
typedef struct { unsigned part; ta_binary64 value; } ta_from_slot;

static ta_binary64 ta_from_part(ta_tinyscript_executor *state, const ta_frame *driver, unsigned part)
{
    const ta_array *parts = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_ITERATE_CALLBACK]));
    return (ta_binary64){.bits = parts ? ta_array_element(state, parts, part) : ta_tag_prefix(TA_VOID)};
}

static bool ta_from_set_part(ta_tinyscript_executor *state, ta_frame *driver, ta_from_slot slot)
{
    if (!ta_push_slot(state, driver->locals[TA_ITERATE_CALLBACK]) || !ta_push_slot(state, ta_iterate_number(slot.part)) ||
        !ta_push_slot(state, slot.value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* A = Construct(C) for an iterable, Construct(C, « len ») for an array-like (at->value, a number);
 * with a C that is no constructor, an array made in C (ArrayCreate, whose length the end sets). */
static bool ta_from_construct(ta_tinyscript_executor *state, ta_frame *driver, const ta_iterate_at *at)
{
    ta_binary64 constructor = ta_from_part(state, driver, TA_FROM_CONSTRUCTOR);
    bool like = at->phase == TA_ITERATE_AF_LIKE_MADE;
    if (ta_from_makes_array(constructor) || !ta_constructs(state, constructor)) { /* IsConstructor(C) false: ArrayCreate. */
        if (like && at->value.number > UINT32_MAX) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        driver->locals[TA_ITERATE_THROWN] = ta_pack_value(TA_VOID, 0);
        return ta_iterate_on(state, driver, (ta_iterate_at){at->mode, at->phase, ta_pack_value(TA_ARRAY, ta_pop(state))});
    }
    if (!ta_construct_receiver(state, constructor, constructor)) return false;
    ta_binary64 receiver = ta_pop_slot(state);
    driver->locals[TA_ITERATE_THROWN] = receiver; /* What the construction makes when it returns no object. */
    return ta_driver_construct(state, driver, &(ta_driver_call_spec){constructor, receiver, &at->value, like ? 1 : 0,
        ta_iterate_step(at->mode, at->phase)});
}

/* CreateDataPropertyOrThrow(A, k, value) without the throw: accepted false where it would; k counts up. */
typedef struct { ta_binary64 value; bool accepted; } ta_from_element;

static bool ta_from_append(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value);

static bool ta_from_define(ta_tinyscript_executor *state, ta_frame *driver, ta_from_element *element)
{
    ta_binary64 value = element->value;
    if (ta_from_makes_array(ta_from_part(state, driver, TA_FROM_CONSTRUCTOR))) { /* Its own array: always accepted. */
        element->accepted = true;
        return ta_from_append(state, driver, value);
    }
    ta_key key;
    if (!ta_property_key(state, driver->locals[TA_ITERATE_KEY], &key)) return false;
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
        .values = {[TA_DESC_VALUE] = value, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, driver->locals[TA_ITERATE_TARGET], key, input}))
        return false;
    element->accepted = ta_unpack_scalar(ta_pop_slot(state)) != 0;
    driver->locals[TA_ITERATE_KEY].number += 1;
    return true;
}

/* Array.from's mapping function run here on the value, when it is a fast function and the fuel
 * lasts (ta_run_fast_function); mapped is false when its call must be a request. */
typedef struct { ta_binary64 value; bool mapped; } ta_from_mapping;

static bool ta_from_fast_map(ta_tinyscript_executor *state, const ta_frame *driver, ta_from_mapping *mapping)
{
    mapping->mapped = false;
    ta_binary64 mapfn = ta_from_part(state, driver, TA_FROM_MAPFN);
    const ta_prepared_function *fn = ta_visit_fast_function(state, mapfn);
    if (!fn || state->native.journal.fuel < 4) return true;
    const ta_binary64 arguments[2] = {mapping->value, driver->locals[TA_ITERATE_KEY]};
    ta_cell_undo_log undo = {0};
    uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
    ta_fast_call call = {.callee = mapfn, .receiver = ta_from_part(state, driver, TA_FROM_THIS), .arguments = arguments,
        .count = 2, .budget = limit, .undo = &undo};
    if (!ta_run_fast_function(state, fn, &call)) return state->hot.status == TA_TINYSCRIPT_YIELD && !state->hot.pending_error;
    state->native.journal.fuel -= (uint64_t)call.cost + 2;
    mapping->value = call.result;
    mapping->mapped = true;
    return true;
}

/* An element of Array.from's own array (no constructor made it), at the next index. */
static bool ta_from_append(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (!ta_push_slot(state, driver->locals[TA_ITERATE_TARGET]) || !ta_push_slot(state, driver->locals[TA_ITERATE_KEY]) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    driver->locals[TA_ITERATE_KEY].number += 1;
    return true;
}

/* Array.from over items whose iteration is built in, stepped in C (each step reads the items as they
 * are then), each value through the mapping function: here when it is fast, else a request whose
 * result ta_iterate_added defines before it steps here again. Done, the length is set. */
static bool ta_from_native(ta_tinyscript_executor *state, ta_frame *driver)
{
    for (unsigned taken = 0;; ++taken) {
        if (taken == TA_VISIT_SKIP) { /* This step's share: the run loop resumes at a safe point. */
            ta_driver_continue(driver, ta_iterate_step(TA_ITERATE_ARRAY_FROM, TA_ITERATE_AF_NATIVE));
            return true;
        }
        ta_list_step step;
        if (!ta_native_iterator_step(state, driver->locals[TA_ITERATE_SOURCE], &step)) return false;
        if (!step.more) return ta_iterate_on(state, driver, (ta_iterate_at){TA_ITERATE_ARRAY_FROM, TA_ITERATE_AF_LENGTH, ta_pack_value(TA_VOID, 0)});
        ta_from_mapping mapping = {step.value, false};
        if (!ta_from_fast_map(state, driver, &mapping)) return false;
        if (!mapping.mapped) {
            const ta_binary64 arguments[2] = {step.value, driver->locals[TA_ITERATE_KEY]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_from_part(state, driver, TA_FROM_MAPFN),
                ta_from_part(state, driver, TA_FROM_THIS), arguments, 2, ta_iterate_step(TA_ITERATE_ARRAY_FROM, TA_ITERATE_ADDED)});
        }
        if (!ta_from_append(state, driver, mapping.value)) return false;
    }
}

/* A value (a Set's) or an entry (a Map's) added to the target in C when the adder is the intrinsic
 * one of the target's kind, a plain Set or Map: added tells; the adder's call is a request otherwise. */
typedef struct { ta_binary64 key, value; bool added; } ta_iterate_entry;
static bool ta_iterate_add(ta_tinyscript_executor *state, const ta_frame *driver, ta_iterate_entry *entry);

/* A value the iteration took: added, passed to the callback, or yielded. */
static bool ta_iterate_value(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_at *at)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0);
    switch (at->mode) {
        case TA_ITERATE_SET: {
            ta_iterate_entry added = {at->value, undefined, false};
            if (!ta_iterate_add(state, driver, &added)) return false;
            if (added.added) break;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_ADDER], locals[TA_ITERATE_TARGET], &at->value, 1,
                ta_iterate_step(at->mode, TA_ITERATE_ADDED)});
        }
        case TA_ITERATE_FOREACH: case TA_ITERATE_SOME: case TA_ITERATE_EVERY: case TA_ITERATE_FIND:
        case TA_ITERATE_GROUP_OBJECT: case TA_ITERATE_GROUP_MAP:
        case TA_ITERATE_HELPER_MAP: case TA_ITERATE_HELPER_FILTER: case TA_ITERATE_HELPER_FLATMAP: {
            locals[TA_ITERATE_VALUE] = at->value;
            const ta_binary64 arguments[2] = {at->value, ta_iterate_number(ta_iterate_count(state, driver, at->mode))};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_CALLBACK], undefined, arguments, 2,
                ta_iterate_step(at->mode, TA_ITERATE_ADDED)});
        }
        case TA_ITERATE_REDUCE: {
            if (locals[TA_ITERATE_COUNTER].number < 0) { /* No initial value: the first value is the accumulator. */
                locals[TA_ITERATE_TARGET] = at->value;
                locals[TA_ITERATE_COUNTER] = ta_iterate_number(1);
                break;
            }
            const ta_binary64 arguments[3] = {locals[TA_ITERATE_TARGET], at->value, locals[TA_ITERATE_COUNTER]};
            locals[TA_ITERATE_COUNTER].number += 1;
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_CALLBACK], undefined, arguments, 3,
                ta_iterate_step(at->mode, TA_ITERATE_ADDED)});
        }
        case TA_ITERATE_ARRAY_FROM: {
            ta_binary64 mapfn = ta_from_part(state, driver, TA_FROM_MAPFN);
            if (ta_tag_kind(mapfn.bits) != TA_VOID) {
                const ta_binary64 arguments[2] = {at->value, locals[TA_ITERATE_KEY]};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){mapfn, ta_from_part(state, driver, TA_FROM_THIS), arguments, 2,
                    ta_iterate_step(at->mode, TA_ITERATE_ADDED)});
            }
            ta_from_element element = {at->value, false};
            if (!ta_from_define(state, driver, &element)) return false;
            if (!element.accepted) {
                at->phase = TA_ITERATE_PHASES;
                return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at->mode, {TA_ERROR_TYPEERROR, "Cannot define the array's element"}});
            }
            break;
        }
        case TA_ITERATE_SUM:
            if (ta_tag_kind(at->value.bits) != TA_NUMBER) {
                at->phase = TA_ITERATE_PHASES;
                return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at->mode, {TA_ERROR_TYPEERROR, "Math.sumPrecise: a value of the iterable is not a Number"}});
            }
            if (!ta_sum_add(state, driver, at->value.number)) return false;
            break;
        case TA_ITERATE_INCLUDES: { /* The values left to skip in the counter (Infinity stays), then SameValueZero. */
            if (locals[TA_ITERATE_COUNTER].number > 0) {
                locals[TA_ITERATE_COUNTER].number -= 1;
                break;
            }
            ta_binary64 search = locals[TA_ITERATE_CALLBACK];
            bool equal = ta_tag_kind(search.bits) == TA_NUMBER && ta_tag_kind(at->value.bits) == TA_NUMBER && search.number == at->value.number;
            if (!equal) {
                if (!ta_same_value(state, search, at->value)) return false;
                equal = ta_pop_slot(state).bits == ta_pack_value(TA_BOOLEAN, 1).bits;
            }
            if (!equal) break;
            locals[TA_ITERATE_TARGET] = ta_pack_value(TA_BOOLEAN, 1);
            at->phase = TA_ITERATE_RETURN; /* Closed, answering true. */
            return true;
        }
        case TA_ITERATE_JOIN: { /* Undefined and null join as "", an object's ToString is a request, a symbol's a TypeError. */
            uint8_t kind = ta_tag_kind(at->value.bits);
            if (ta_object_type(kind))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING), undefined,
                    &at->value, 1, ta_iterate_step(at->mode, TA_ITERATE_JOIN_VALUE)});
            if (kind == TA_SYMBOL) {
                at->phase = TA_ITERATE_PHASES;
                return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at->mode, {TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string"}});
            }
            ta_binary64 text = at->value;
            if (kind != TA_STRING && kind != TA_VOID && kind != TA_NULL) {
                if (!ta_value_string(state, at->value)) return false;
                text = ta_pack_value(TA_STRING, ta_pop(state));
            }
            if (!ta_list_append(state, locals[TA_ITERATE_TARGET], text)) return false;
            break;
        }
        case TA_ITERATE_LIST_FORMAT:
            if (ta_tag_kind(at->value.bits) != TA_STRING) {
                at->phase = TA_ITERATE_PHASES;
                return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at->mode, {TA_ERROR_TYPEERROR, "Iterable yielded a value that is not a string"}});
            }
            if (!ta_list_append(state, locals[TA_ITERATE_TARGET], at->value)) return false;
            break;
        case TA_ITERATE_HELPER_TAKE: return ta_iterate_yield(state, driver, (ta_iterate_yielded){at->value, false});
        case TA_ITERATE_HELPER_CHUNKS: case TA_ITERATE_HELPER_WINDOWS: {
            /* The value appended to the buffer (a full window first drops its oldest); a full chunk is
             * yielded and a new buffer started, a full window yielded as a copy. */
            uint64_t *slots = ta_iterate_slots(state, driver);
            if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            double size = ((ta_binary64){.bits = slots[TA_HELPER_CALLBACK]}).number;
            if (size < 0) size = -size; /* Windows' "allow-partial". */
            ta_binary64 buffer = {.bits = slots[TA_HELPER_BUFFER]};
            const ta_array *list = ta_tag_kind(buffer.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(buffer)) : NULL;
            if (!list || (at->mode == TA_ITERATE_HELPER_WINDOWS && list->length == size)) {
                if (list) {
                    if (!ta_list_copy_push(state, &(ta_list_copy){buffer, 1, at->value, true})) return false;
                } else if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW) || !ta_push_slot(state, ta_pack_value(TA_ARRAY, ta_pop(state))) ||
                    !ta_list_append(state, *ta_peek(state, 0), at->value)) return false;
                buffer = ta_pop_slot(state);
                if (!(slots = ta_iterate_slots(state, driver))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                slots[TA_HELPER_BUFFER] = buffer.bits;
            } else if (!ta_list_append(state, buffer, at->value)) return false;
            if (!(list = ta_array_at(state, ta_unpack_scalar(buffer)))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (list->length < size) break;
            if (at->mode == TA_ITERATE_HELPER_CHUNKS) {
                if (!(slots = ta_iterate_slots(state, driver))) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                slots[TA_HELPER_BUFFER] = undefined.bits;
                locals[TA_ITERATE_VALUE] = buffer; /* Kept while the result is made. */
            } else {
                if (!ta_list_copy_push(state, &(ta_list_copy){buffer, 0, undefined, false})) return false;
                locals[TA_ITERATE_VALUE] = ta_pop_slot(state);
            }
            return ta_iterate_yield(state, driver, (ta_iterate_yielded){locals[TA_ITERATE_VALUE], false});
        }
        case TA_ITERATE_HELPER_DROP: {
            uint64_t *slots = ta_iterate_slots(state, driver);
            if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            double left = ((ta_binary64){.bits = slots[TA_HELPER_CALLBACK]}).number;
            if (left <= 0) return ta_iterate_yield(state, driver, (ta_iterate_yielded){at->value, false});
            if (left - left == 0) slots[TA_HELPER_CALLBACK] = ta_iterate_number(left - 1).bits; /* Infinity stays. */
            break;
        }
        default: { /* COLLECT, TYPED and PARAMS append the value to the list. */
            const ta_array *list = ta_array_at(state, ta_unpack_scalar(locals[TA_ITERATE_TARGET]));
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_push_slot(state, locals[TA_ITERATE_TARGET]) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, list->length)) ||
                !ta_push_slot(state, at->value) || !ta_define_array_result(state)) return false;
            ta_drop(state, 1);
        }
    }
    at->phase = TA_ITERATE_STEP;
    return true;
}

/* AddValueToKeyedGroup (7.3.35): the value (the value operand) appended to the group of key in the
 * target, a group made when the key has none. A Map's key -0 is +0; an object's key is a property
 * key already, the target an object with a null prototype whose own properties are the groups. */
static bool ta_iterate_group(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 key)
{
    ta_binary64 *locals = driver->locals, target = locals[TA_ITERATE_TARGET], group;
    bool map = ta_tag_kind(target.bits) == TA_MAP;
    ta_map_pair pair = {0};
    ta_key property;
    uint64_t found;
    bool present;
    if (map) {
        if (ta_tag_kind(key.bits) == TA_NUMBER && key.number == 0) key = ta_iterate_number(0);
        pair.key = (ta_key){.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
        const ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(target), TA_MAP);
        if (!table || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        present = ta_map_get(table, &pair.key, &found);
    } else {
        if (!ta_property_key(state, key, &property)) return false;
        present = ta_chain_lookup(state, (ta_key_query){target, &property}, &found);
    }
    if (present) group.bits = found;
    else {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        group = ta_pack_value(TA_ARRAY, ta_pop(state));
        if (map) {
            ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(target), TA_MAP);
            pair.value = group.bits;
            if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_map_put(table, &pair, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        } else {
            ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
            ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
                .values = {[TA_DESC_VALUE] = group, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
            if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, target, property, input}))
                return false;
            ta_drop(state, 1);
        }
    }
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(group));
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, group) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, list->length)) ||
        !ta_push_slot(state, locals[TA_ITERATE_VALUE]) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* Whether method, read as items' @@iterator, is the built-in one for items of that kind. */
static bool ta_native_iterable(ta_binary64 method, uint8_t kind)
{
    if (ta_tag_kind(method.bits) != TA_NATIVE) return false;
    uint32_t id = (uint32_t)method.bits;
    switch (kind) {
        case TA_ARRAY: return id == TA_NATIVE_ARRAY_VALUES;
        case TA_STRING: return id == TA_NATIVE_PROTO_STRING_ITERATOR;
        case TA_MAP: return id == TA_NATIVE_PROTO_MAP_ENTRIES;
        case TA_SET: return id == TA_NATIVE_PROTO_SET_VALUES;
        default: return id == TA_NATIVE_PROTO_ITERATOR_ITERATOR; /* TA_ITERATOR */
    }
}

/* items' @@iterator read in C, when no getter or trap can run while it is or while the items are
 * read: the method, and the built-in iterator to step in C (ta_native_iterator_step) when the
 * method is the built-in one of the items' kind. Both stay undefined for any other items. */
typedef struct { ta_binary64 method, iterator; } ta_builtin_iteration;

static bool ta_builtin_iterator(ta_tinyscript_executor *state, ta_binary64 items, ta_builtin_iteration *found)
{
    found->method = found->iterator = ta_pack_value(TA_VOID, 0);
    uint8_t kind = ta_tag_kind(items.bits);
    if (ta_has_guest_accessors(state) || ta_proxy_object(state, items) ||
        !(kind == TA_ARRAY || kind == TA_STRING || kind == TA_MAP || kind == TA_SET || kind == TA_ITERATOR)) return true;
    if (!ta_push_slot(state, items) || !ta_push_slot(state, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR)) ||
        !ta_property_access(state, TA_INTRINSIC_PROPERTY_READ)) return false;
    found->method = ta_pop_slot(state);
    return !ta_native_iterable(found->method, kind) || ta_native_iterator(state, items, &found->iterator);
}

static bool ta_iterate_add(ta_tinyscript_executor *state, const ta_frame *driver, ta_iterate_entry *entry)
{
    ta_binary64 adder = driver->locals[TA_ITERATE_ADDER], target = driver->locals[TA_ITERATE_TARGET];
    uint8_t kind = ta_tag_kind(target.bits);
    if (adder.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_FROMENTRIES).bits) {
        /* Object.fromEntries: CreateDataPropertyOrThrow(target, ToPropertyKey(key), value). */
        entry->added = true;
        return ta_define_entry(state, &(ta_data_entry){target, entry->key, entry->value});
    }
    entry->added = (kind == TA_SET && adder.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_SET_ADD).bits) ||
        (kind == TA_MAP && adder.bits == ta_pack_value(TA_NATIVE, TA_NATIVE_MAP_SET).bits);
    if (!entry->added) return true;
    ta_binary64 key = entry->key;
    if (ta_tag_kind(key.bits) == TA_NUMBER && key.number == 0) key = ta_pack_value(TA_NUMBER, 0); /* -0 is +0. */
    ta_map_pair pair = {.key = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)}, .value = entry->value.bits};
    ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(target), kind);
    if (!table || !ta_make_key(state, &pair.key)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    return (kind == TA_SET ? ta_set_add(table, &pair.key, ta_heap_arena(state)) : ta_map_put(table, &pair, ta_heap_arena(state))) ||
        ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
}

/* new Set(items) and new Map(items) whose items' iteration is built in, stepped in C (the next phase
 * marks it with an undefined next method): each value, or each entry's 0 and 1 when the entry is an
 * array, is added (ta_iterate_add) or passed to the adder's call, a request; another entry goes
 * through the protocol's entry phases. 256 values a step. */
static bool ta_iterate_native(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    bool set = mode == TA_ITERATE_SET;
    for (unsigned taken = 0; taken < TA_VISIT_SKIP; ++taken) {
        ta_list_step step;
        if (!ta_native_iterator_step(state, locals[TA_ITERATE_SOURCE], &step)) return false;
        if (!step.more) return ta_iterate_finish(state, driver, mode);
        if (mode == TA_ITERATE_SUM) {
            ta_iterate_at at = {mode, TA_ITERATE_NATIVE_STEP, step.value};
            if (!ta_iterate_value(state, driver, &at)) return false;
            if (at.phase == TA_ITERATE_PHASES) return true; /* Closed with its TypeError. */
            continue;
        }
        ta_binary64 entry[2] = {step.value, ta_pack_value(TA_VOID, 0)};
        if (!set) {
            const ta_array *pair = ta_tag_kind(step.value.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(step.value)) : NULL;
            if (!pair) return ta_iterate_on(state, driver, (ta_iterate_at){mode, TA_ITERATE_VALUE_GOT, step.value});
            entry[0].bits = ta_array_element(state, pair, 0);
            entry[1].bits = ta_array_element(state, pair, 1);
            /* An object key's conversion may be guest code: the protocol's entry phases request it. */
            if (mode == TA_ITERATE_ENTRIES && ta_object_type(ta_tag_kind(entry[0].bits)))
                return ta_iterate_on(state, driver, (ta_iterate_at){mode, TA_ITERATE_VALUE_GOT, step.value});
        }
        ta_iterate_entry added = {entry[0], entry[1], false};
        if (!ta_iterate_add(state, driver, &added)) return false;
        if (!added.added)
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_ADDER], locals[TA_ITERATE_TARGET], entry,
                set ? 1 : 2, ta_iterate_step(mode, TA_ITERATE_ADDED)});
    }
    ta_driver_continue(driver, ta_iterate_step(mode, TA_ITERATE_NATIVE_STEP));
    return true;
}

/* The callback's result: a method may answer at once (closing the iterator), a helper may yield,
 * and a flatMap's result is the iterable it goes into. *again tells to go on from at->phase. */
static bool ta_iterate_added(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_at *at)
{
    ta_binary64 *locals = driver->locals;
    unsigned mode = at->mode;
    bool truth = false;
    if ((mode == TA_ITERATE_SOME || mode == TA_ITERATE_EVERY || mode == TA_ITERATE_FIND || mode == TA_ITERATE_HELPER_FILTER) &&
        !ta_iterate_truth(state, at->value, &truth)) return false;
    at->phase = TA_ITERATE_STEP;
    if ((mode == TA_ITERATE_SET || mode == TA_ITERATE_MAP || mode == TA_ITERATE_ENTRIES) && ta_tag_kind(locals[TA_ITERATE_NEXT].bits) == TA_VOID)
        at->phase = TA_ITERATE_NATIVE_STEP; /* Stepped in C (ta_iterate_native). */
    if ((mode == TA_ITERATE_SOME && truth) || (mode == TA_ITERATE_EVERY && !truth)) {
        locals[TA_ITERATE_TARGET] = ta_pack_value(TA_BOOLEAN, truth);
        at->phase = TA_ITERATE_RETURN;
    } else if (mode == TA_ITERATE_FIND && truth) {
        locals[TA_ITERATE_TARGET] = locals[TA_ITERATE_VALUE];
        at->phase = TA_ITERATE_RETURN;
    } else if (mode == TA_ITERATE_REDUCE) {
        locals[TA_ITERATE_TARGET] = at->value;
    } else if (mode == TA_ITERATE_ARRAY_FROM) {
        ta_from_element element = {at->value, false};
        if (!ta_from_define(state, driver, &element)) return false;
        if (!element.accepted) {
            at->phase = TA_ITERATE_PHASES;
            return ta_iterate_close_error(state, driver, &(ta_iterate_fault){mode, {TA_ERROR_TYPEERROR, "Cannot define the array's element"}});
        }
        if (ta_tag_kind(locals[TA_ITERATE_NEXT].bits) == TA_VOID) at->phase = TA_ITERATE_AF_NATIVE; /* Stepped in C. */
    } else if (mode == TA_ITERATE_GROUP_OBJECT && ta_object_type(ta_tag_kind(at->value.bits))) {
        /* ToPropertyKey of an object, as String(key): a request, whose throw closes the iterator. */
        at->phase = TA_ITERATE_PHASES;
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
            ta_pack_value(TA_VOID, 0), &at->value, 1, ta_iterate_step(mode, TA_ITERATE_GROUP_KEYED)});
    } else if (mode == TA_ITERATE_GROUP_OBJECT || mode == TA_ITERATE_GROUP_MAP) {
        return ta_iterate_group(state, driver, at->value);
    } else if (mode == TA_ITERATE_HELPER_MAP) {
        at->phase = TA_ITERATE_PHASES; /* Yielded. */
        return ta_iterate_yield(state, driver, (ta_iterate_yielded){at->value, false});
    } else if (mode == TA_ITERATE_HELPER_FILTER && truth) {
        at->phase = TA_ITERATE_PHASES;
        return ta_iterate_yield(state, driver, (ta_iterate_yielded){locals[TA_ITERATE_VALUE], false});
    } else if (mode == TA_ITERATE_HELPER_FLATMAP) {
        /* GetIteratorFlattenable (7.4.13) with reject-primitives: what it throws closes the underlying iterator. */
        if (!ta_object_type(ta_tag_kind(at->value.bits)))
            return ta_iterate_close_error(state, driver, &(ta_iterate_fault){mode, {TA_ERROR_TYPEERROR, "flatMap's mapper returned a value that is not an object"}});
        locals[TA_ITERATE_VALUE] = at->value;
        at->phase = TA_ITERATE_FLAT_METHOD;
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){at->value, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
            ta_iterate_step(mode, TA_ITERATE_FLAT_METHOD), &at->value});
        if (got != TA_DRIVER_GET_VALUE) {
            at->phase = TA_ITERATE_PHASES;
            return got == TA_DRIVER_GET_REQUESTED;
        }
    }
    return true;
}

/* The iteration from a phase, with the value it takes, until a request, the end or an error. */
static bool ta_iterate_on(ta_tinyscript_executor *state, ta_frame *driver, ta_iterate_at at)
{
    ta_binary64 *locals = driver->locals, undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 return_key = ta_iterate_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_GENERATOR_RETURN);
    unsigned indices = 0; /* An array-like's elements read in this step. */
    for (;;) {
        ta_driver_got got = TA_DRIVER_GET_VALUE;
        switch (at.phase) {
            case TA_ITERATE_ADDER_READ:
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_TARGET], at.mode == TA_ITERATE_SET ?
                    ta_iterate_key(TA_NATIVE_NAME_REFERENCE + TA_NATIVE_SET_ADD) : ta_iterate_key(TA_FIELD_SET),
                    ta_iterate_step(at.mode, TA_ITERATE_ADDER_GOT), &at.value});
                at.phase = TA_ITERATE_ADDER_GOT;
                break;
            case TA_ITERATE_ADDER_GOT:
                if (!ta_callable(at.value))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, at.mode == TA_ITERATE_SET ? "'add' returned for property 'add' of object is not a function" :
                        "'set' returned for property 'set' of object is not a function");
                locals[TA_ITERATE_ADDER] = at.value;
                at.phase = TA_ITERATE_START;
                if (at.mode == TA_ITERATE_SET || at.mode == TA_ITERATE_MAP || at.mode == TA_ITERATE_ENTRIES) { /* Built-in iteration steps in C. */
                    ta_builtin_iteration builtin;
                    if (!ta_builtin_iterator(state, locals[TA_ITERATE_SOURCE], &builtin)) return false;
                    if (ta_tag_kind(builtin.iterator.bits) != TA_VOID) {
                        locals[TA_ITERATE_SOURCE] = builtin.iterator;
                        locals[TA_ITERATE_NEXT] = undefined;
                        return ta_iterate_native(state, driver, at.mode);
                    }
                }
                continue;
            case TA_ITERATE_NATIVE_STEP: return ta_iterate_native(state, driver, at.mode);
            case TA_ITERATE_JOIN_CONVERT: /* An object separator's ToString, a request, before the iterator's next is read. */
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING), undefined,
                    &locals[TA_ITERATE_CALLBACK], 1, ta_iterate_step(at.mode, TA_ITERATE_JOIN_SEPARATOR)});
            case TA_ITERATE_JOIN_SEPARATOR:
                locals[TA_ITERATE_CALLBACK] = at.value;
                at.value = locals[TA_ITERATE_SOURCE];
                at.phase = TA_ITERATE_ITERATOR;
                continue;
            case TA_ITERATE_LIMIT: { /* take's or drop's object limit: Number(limit), a request answered here, before next is read. */
                if (ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER), undefined,
                        &at.value, 1, ta_iterate_step(at.mode, TA_ITERATE_LIMIT)});
                double integer;
                const char *refusal = ta_iterate_limit(at.value.number, &integer);
                if (refusal) return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_RANGEERROR, refusal}});
                locals[TA_ITERATE_CALLBACK] = ta_iterate_number(integer);
                at.value = locals[TA_ITERATE_SOURCE];
                at.phase = TA_ITERATE_ITERATOR;
                continue;
            }
            case TA_ITERATE_TYPED_FILLED: return ta_driver_return(state, driver, at.value); /* The fill driver's typed array. */
            case TA_ITERATE_JOIN_VALUE: /* An object value's ToString answered. */
                if (!ta_list_append(state, locals[TA_ITERATE_TARGET], at.value)) return false;
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_START: {
                ta_binary64 iterable = locals[TA_ITERATE_SOURCE];
                uint8_t kind = ta_tag_kind(iterable.bits);
                if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "object is not iterable");
                got = ta_driver_get(state, driver, &(ta_driver_read){iterable, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    ta_iterate_step(at.mode, TA_ITERATE_METHOD), &at.value});
                at.phase = TA_ITERATE_METHOD;
                break;
            }
            case TA_ITERATE_METHOD:
                if (at.mode == TA_ITERATE_FROM && (ta_tag_kind(at.value.bits) == TA_VOID || ta_tag_kind(at.value.bits) == TA_NULL)) {
                    at.value = locals[TA_ITERATE_SOURCE]; /* GetIteratorFlattenable: the object is its own iterator. */
                    at.phase = TA_ITERATE_ITERATOR;
                    continue;
                }
                if (at.mode == TA_ITERATE_ARRAY_FROM) {
                    uint8_t kind = ta_tag_kind(at.value.bits);
                    if (kind == TA_VOID || kind == TA_NULL) {
                        at.phase = TA_ITERATE_AF_LIKE;
                        continue;
                    }
                    if (!ta_callable(at.value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object is not iterable");
                    locals[TA_ITERATE_VALUE] = at.value; /* The iterator method, called once A is made. */
                    return ta_from_construct(state, driver, &(ta_iterate_at){at.mode, TA_ITERATE_AF_MADE, undefined});
                }
                if (!ta_callable(at.value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "object is not iterable");
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_ITERATOR)});
            case TA_ITERATE_ITERATOR:
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object");
                locals[TA_ITERATE_SOURCE] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_NEXT),
                    ta_iterate_step(at.mode, TA_ITERATE_NEXT_METHOD), &at.value});
                at.phase = TA_ITERATE_NEXT_METHOD;
                break;
            case TA_ITERATE_NEXT_METHOD:
                locals[TA_ITERATE_NEXT] = at.value;
                if (at.mode == TA_ITERATE_HELPER_MAKE) {
                    const ta_binary64 slots[TA_HELPER_SLOTS] = {
                        [TA_HELPER_UNDERLYING] = locals[TA_ITERATE_SOURCE], [TA_HELPER_NEXT] = at.value,
                        [TA_HELPER_CALLBACK] = locals[TA_ITERATE_CALLBACK], [TA_HELPER_COUNTER] = ta_iterate_number(0),
                        [TA_HELPER_KIND] = locals[TA_ITERATE_KEY], [TA_HELPER_STATE] = ta_iterate_number(TA_HELPER_SUSPENDED_START),
                        [TA_HELPER_INNER] = undefined, [TA_HELPER_INNER_NEXT] = undefined,
                    };
                    if (!ta_iterator_helper_make(state, slots)) return false;
                    return ta_driver_return(state, driver, ta_pop_slot(state));
                }
                if (at.mode == TA_ITERATE_FROM) {
                    /* OrdinaryHasInstance(%Iterator%, iterator): returned as it is, else wrapped. */
                    ta_binary64 prototype = ta_pack_value(TA_RECORD, ta_well_known_id(state, TA_WELL_KNOWN_ITERATOR_PROTOTYPE));
                    if (!ta_prototype_test(state, prototype, locals[TA_ITERATE_SOURCE])) return false;
                    if (ta_unpack_scalar(ta_pop_slot(state)) != 0) return ta_driver_return(state, driver, locals[TA_ITERATE_SOURCE]);
                    const ta_binary64 slots[TA_HELPER_SLOTS] = {
                        [TA_HELPER_UNDERLYING] = locals[TA_ITERATE_SOURCE], [TA_HELPER_NEXT] = at.value, [TA_HELPER_CALLBACK] = undefined,
                        [TA_HELPER_COUNTER] = ta_iterate_number(0), [TA_HELPER_KIND] = ta_iterate_number(TA_HELPER_WRAP),
                        [TA_HELPER_STATE] = ta_iterate_number(TA_HELPER_SUSPENDED_START), [TA_HELPER_INNER] = undefined,
                        [TA_HELPER_INNER_NEXT] = undefined,
                    };
                    if (!ta_iterator_helper_make(state, slots)) return false;
                    return ta_driver_return(state, driver, ta_pop_slot(state));
                }
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_STEP:
                return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_NEXT], locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_RESULT)});
            case TA_ITERATE_RESULT:
                if (at.mode == TA_ITERATE_WRAP_NEXT) return ta_driver_return(state, driver, at.value); /* Call(next, iterator) as it is. */
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator result is not an object");
                locals[TA_ITERATE_VALUE] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_DONE),
                    ta_iterate_step(at.mode, TA_ITERATE_DONE), &at.value});
                at.phase = TA_ITERATE_DONE;
                break;
            case TA_ITERATE_DONE: {
                bool done;
                if (!ta_iterate_truth(state, at.value, &done)) return false;
                if (done) return ta_iterate_finish(state, driver, at.mode);
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_VALUE], ta_iterate_key(TA_FIELD_VALUE),
                    ta_iterate_step(at.mode, TA_ITERATE_VALUE_GOT), &at.value});
                at.phase = TA_ITERATE_VALUE_GOT;
                break;
            }
            case TA_ITERATE_VALUE_GOT:
                if (at.mode == TA_ITERATE_MAP || at.mode == TA_ITERATE_ENTRIES) {
                    if (!ta_object_type(ta_tag_kind(at.value.bits)))
                        return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "Iterator value is not an entry object"}});
                    locals[TA_ITERATE_VALUE] = at.value;
                    got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_pack_value(TA_NUMBER, 0),
                        ta_iterate_step(at.mode, TA_ITERATE_ENTRY_KEY), &at.value});
                    at.phase = TA_ITERATE_ENTRY_KEY;
                    break;
                }
                at.phase = TA_ITERATE_PHASES;
                if (!ta_iterate_value(state, driver, &at)) return false;
                if (at.phase == TA_ITERATE_PHASES) return true; /* A request, or the driver answered. */
                continue;
            case TA_ITERATE_ENTRY_KEY:
                locals[TA_ITERATE_KEY] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_VALUE], ta_pack_value(TA_NUMBER, 1),
                    ta_iterate_step(at.mode, TA_ITERATE_ENTRY_VALUE), &at.value});
                at.phase = TA_ITERATE_ENTRY_VALUE;
                break;
            case TA_ITERATE_ENTRY_VALUE: {
                if (at.mode == TA_ITERATE_ENTRIES && ta_object_type(ta_tag_kind(locals[TA_ITERATE_KEY].bits))) {
                    /* ToPropertyKey of an object, as String(key): a request, whose throw closes the iterator. */
                    locals[TA_ITERATE_VALUE] = at.value;
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING),
                        undefined, &locals[TA_ITERATE_KEY], 1, ta_iterate_step(at.mode, TA_ITERATE_GROUP_KEYED)});
                }
                const ta_binary64 arguments[2] = {locals[TA_ITERATE_KEY], at.value};
                ta_iterate_entry added = {arguments[0], arguments[1], false};
                if (!ta_iterate_add(state, driver, &added)) return false;
                if (!added.added)
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_ADDER], locals[TA_ITERATE_TARGET], arguments, 2,
                        ta_iterate_step(at.mode, TA_ITERATE_ADDED)});
                at.phase = ta_tag_kind(locals[TA_ITERATE_NEXT].bits) == TA_VOID ? TA_ITERATE_NATIVE_STEP : TA_ITERATE_STEP;
                continue;
            }
            case TA_ITERATE_GROUP_KEYED: /* An object key's String: its group, or the entry's key. */
                if (at.mode == TA_ITERATE_ENTRIES) {
                    if (!ta_define_entry(state, &(ta_data_entry){locals[TA_ITERATE_TARGET], at.value, locals[TA_ITERATE_VALUE]})) return false;
                    at.phase = ta_tag_kind(locals[TA_ITERATE_NEXT].bits) == TA_VOID ? TA_ITERATE_NATIVE_STEP : TA_ITERATE_STEP;
                    continue;
                }
                if (!ta_iterate_group(state, driver, at.value)) return false;
                at.phase = TA_ITERATE_STEP;
                continue;
            case TA_ITERATE_ADDED:
                if (!ta_iterate_added(state, driver, &at)) return false;
                if (at.phase == TA_ITERATE_PHASES) return true;
                if (at.phase == TA_ITERATE_FLAT_METHOD) break; /* The @@iterator read in C: on with its value. */
                continue;
            case TA_ITERATE_CLOSE_METHOD:
                if (!ta_callable(at.value)) return ta_iterate_throw(state, driver, &(ta_iterate_at){at.mode, at.phase, locals[TA_ITERATE_THROWN]});
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_CLOSED)});
            case TA_ITERATE_CLOSED:
                return ta_iterate_throw(state, driver, &(ta_iterate_at){at.mode, at.phase, locals[TA_ITERATE_THROWN]});
            case TA_ITERATE_REFUSED:
                return ta_iterate_close(state, driver, &(ta_iterate_at){at.mode, TA_ITERATE_CLOSE_METHOD, at.value});
            case TA_ITERATE_RETURN: /* IteratorClose with a normal completion: what return throws is thrown. */
                at.phase = TA_ITERATE_RETURN_METHOD;
                if (ta_tag_kind(locals[TA_ITERATE_SOURCE].bits) == TA_VOID) {
                    at.value = undefined;
                    continue;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_SOURCE], return_key,
                    ta_iterate_step(at.mode, TA_ITERATE_RETURN_METHOD), &at.value});
                at.phase = TA_ITERATE_RETURN_METHOD;
                break;
            case TA_ITERATE_RETURN_METHOD: {
                uint8_t kind = ta_tag_kind(at.value.bits);
                if (kind != TA_VOID && kind != TA_NULL) {
                    if (!ta_callable(at.value)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The iterator's return is not a function");
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_SOURCE], NULL, 0,
                        ta_iterate_step(at.mode, TA_ITERATE_RETURNED)});
                }
                if (at.mode == TA_ITERATE_WRAP_RETURN) {
                    if (!ta_iteration_result(state, undefined, true)) return false;
                    return ta_driver_return(state, driver, ta_pack_value(TA_RECORD, ta_pop(state)));
                }
            }
            /* fall through */
            case TA_ITERATE_RETURNED:
                if (at.mode == TA_ITERATE_WRAP_RETURN) return ta_driver_return(state, driver, at.value); /* Call(return, iterator) as it is. */
                if (at.phase == TA_ITERATE_RETURNED && !ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "The iterator's return result is not an object");
                if (at.mode >= TA_ITERATE_HELPER_MAP) return ta_iterate_yield(state, driver, (ta_iterate_yielded){undefined, true});
                return ta_driver_return(state, driver, locals[TA_ITERATE_TARGET]);
            case TA_ITERATE_ENTER: { /* A helper's next or return (27.1.2.1.1, 27.1.2.1.2). */
                uint64_t *slots = ta_iterate_slots(state, driver);
                if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                bool inner = ta_tag_kind(slots[TA_HELPER_INNER]) != TA_VOID;
                unsigned kind = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number;
                if ((kind == TA_HELPER_CHUNKS || kind == TA_HELPER_WINDOWS) && ta_tag_kind(slots[TA_HELPER_BUFFER]) == TA_NULL)
                    return ta_iterate_yield(state, driver, (ta_iterate_yielded){undefined, true}); /* Exhausted: no next, no return. */
                at.phase = TA_ITERATE_STEP;
                if (at.mode == TA_ITERATE_HELPER_RETURN) at.phase = inner ? TA_ITERATE_FLAT_CLOSE : TA_ITERATE_RETURN;
                else if (at.mode == TA_ITERATE_HELPER_FLATMAP && inner) at.phase = TA_ITERATE_FLAT_STEP;
                else if (at.mode == TA_ITERATE_HELPER_CONCAT) at.phase = inner ? TA_ITERATE_FLAT_STEP : TA_ITERATE_CONCAT_ITEM;
                else if (at.mode == TA_ITERATE_HELPER_TAKE) {
                    double left = ((ta_binary64){.bits = slots[TA_HELPER_CALLBACK]}).number;
                    if (left <= 0) at.phase = TA_ITERATE_RETURN;
                    else if (left - left == 0) slots[TA_HELPER_CALLBACK] = ta_iterate_number(left - 1).bits;
                }
                continue;
            }
            case TA_ITERATE_FLAT_METHOD: {
                uint8_t kind = ta_tag_kind(at.value.bits);
                if (kind == TA_VOID || kind == TA_NULL) { /* The mapper's result is the iterator itself. */
                    at.value = locals[TA_ITERATE_VALUE];
                    at.phase = TA_ITERATE_FLAT_ITERATOR;
                    continue;
                }
                if (!ta_callable(at.value))
                    return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "Symbol.iterator is not a function"}});
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_VALUE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_ITERATOR)});
            }
            case TA_ITERATE_FLAT_ITERATOR:
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "Result of the Symbol.iterator method is not an object"}});
                locals[TA_ITERATE_KEY] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_NEXT),
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_NEXT_METHOD), &at.value});
                at.phase = TA_ITERATE_FLAT_NEXT_METHOD;
                break;
            case TA_ITERATE_FLAT_NEXT_METHOD: {
                uint64_t *slots = ta_iterate_slots(state, driver);
                if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                slots[TA_HELPER_INNER] = locals[TA_ITERATE_KEY].bits;
                slots[TA_HELPER_INNER_NEXT] = at.value.bits;
                at.phase = TA_ITERATE_FLAT_STEP;
                continue;
            }
            case TA_ITERATE_FLAT_STEP: {
                uint64_t *slots = ta_iterate_slots(state, driver);
                if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                return ta_driver_call(state, driver, &(ta_driver_call_spec){(ta_binary64){.bits = slots[TA_HELPER_INNER_NEXT]},
                    (ta_binary64){.bits = slots[TA_HELPER_INNER]}, NULL, 0, ta_iterate_step(at.mode, TA_ITERATE_FLAT_RESULT)});
            }
            case TA_ITERATE_FLAT_RESULT:
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "Iterator result is not an object"}});
                locals[TA_ITERATE_VALUE] = at.value;
                got = ta_driver_get(state, driver, &(ta_driver_read){at.value, ta_iterate_key(TA_FIELD_DONE),
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_DONE), &at.value});
                at.phase = TA_ITERATE_FLAT_DONE;
                break;
            case TA_ITERATE_FLAT_DONE: {
                bool done;
                if (!ta_iterate_truth(state, at.value, &done)) return false;
                if (done) { /* The inner iterator is done: on with the underlying one. */
                    uint64_t *slots = ta_iterate_slots(state, driver);
                    if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                    slots[TA_HELPER_INNER] = slots[TA_HELPER_INNER_NEXT] = undefined.bits;
                    at.phase = at.mode == TA_ITERATE_HELPER_CONCAT ? TA_ITERATE_CONCAT_ITEM : TA_ITERATE_STEP;
                    continue;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_VALUE], ta_iterate_key(TA_FIELD_VALUE),
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_VALUE), &at.value});
                at.phase = TA_ITERATE_FLAT_VALUE;
                break;
            }
            case TA_ITERATE_FLAT_VALUE:
                return ta_iterate_yield(state, driver, (ta_iterate_yielded){at.value, false});
            case TA_ITERATE_FLAT_CLOSE: { /* return closes the inner iterator first; what that throws closes the underlying one. */
                uint64_t *slots = ta_iterate_slots(state, driver);
                if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                locals[TA_ITERATE_KEY].bits = slots[TA_HELPER_INNER];
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_KEY], return_key,
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_CLOSE_METHOD), &at.value});
                at.phase = TA_ITERATE_FLAT_CLOSE_METHOD;
                break;
            }
            case TA_ITERATE_FLAT_CLOSE_METHOD: {
                uint8_t kind = ta_tag_kind(at.value.bits);
                if (kind == TA_VOID || kind == TA_NULL) {
                    at.phase = TA_ITERATE_RETURN;
                    continue;
                }
                if (!ta_callable(at.value))
                    return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "The iterator's return is not a function"}});
                return ta_driver_call(state, driver, &(ta_driver_call_spec){at.value, locals[TA_ITERATE_KEY], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_CLOSED)});
            }
            case TA_ITERATE_CONCAT_PREP: { /* Iterator.concat: check each item and Get(item, @@iterator). */
                const ta_array *args = ta_array_at(state, ta_unpack_scalar(locals[TA_ITERATE_SOURCE]));
                double index = locals[TA_ITERATE_KEY].number;
                if (!args) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (index >= args->length) {
                    const ta_binary64 slots[TA_HELPER_SLOTS] = {
                        [TA_HELPER_UNDERLYING] = undefined, [TA_HELPER_NEXT] = undefined,
                        [TA_HELPER_CALLBACK] = locals[TA_ITERATE_TARGET],
                        [TA_HELPER_COUNTER] = ta_iterate_number(0), [TA_HELPER_KIND] = ta_iterate_number(TA_HELPER_CONCAT),
                        [TA_HELPER_STATE] = ta_iterate_number(TA_HELPER_SUSPENDED_START),
                        [TA_HELPER_INNER] = undefined, [TA_HELPER_INNER_NEXT] = undefined,
                    };
                    if (!ta_iterator_helper_make(state, slots)) return false;
                    return ta_driver_return(state, driver, ta_pop_slot(state));
                }
                ta_binary64 item = {.bits = ta_array_element(state, args, index)};
                if (!ta_object_type(ta_tag_kind(item.bits)))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.concat requires objects");
                locals[TA_ITERATE_VALUE] = item;
                got = ta_driver_get(state, driver, &(ta_driver_read){item, ta_pack_value(TA_SYMBOL, TA_WELL_KNOWN_ITERATOR),
                    ta_iterate_step(at.mode, TA_ITERATE_CONCAT_GOT), &at.value});
                at.phase = TA_ITERATE_CONCAT_GOT;
                break;
            }
            case TA_ITERATE_CONCAT_GOT:
                if (!ta_callable(at.value))
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.concat item is not iterable");
                if (!ta_list_append(state, locals[TA_ITERATE_TARGET], locals[TA_ITERATE_VALUE]) ||
                    !ta_list_append(state, locals[TA_ITERATE_TARGET], at.value)) return false;
                locals[TA_ITERATE_KEY].number += 1;
                at.phase = TA_ITERATE_CONCAT_PREP;
                continue;
            case TA_ITERATE_CONCAT_ITEM: { /* Iterator.concat: the next item's iterator, or done. */
                uint64_t *slots = ta_iterate_slots(state, driver);
                if (!slots) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                const ta_array *items = ta_array_at(state, ta_unpack_scalar((ta_binary64){.bits = slots[TA_HELPER_CALLBACK]}));
                double index = ((ta_binary64){.bits = slots[TA_HELPER_COUNTER]}).number;
                if (!items) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
                if (2 * index >= items->length) return ta_iterate_yield(state, driver, (ta_iterate_yielded){undefined, true});
                slots[TA_HELPER_COUNTER] = ta_iterate_number(index + 1).bits;
                locals[TA_ITERATE_VALUE].bits = ta_array_element(state, items, 2 * index);
                ta_binary64 method = {.bits = ta_array_element(state, items, 2 * index + 1)};
                return ta_driver_call(state, driver, &(ta_driver_call_spec){method, locals[TA_ITERATE_VALUE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_FLAT_ITERATOR)});
            }
            case TA_ITERATE_AF_MADE: /* A = Construct(C); then GetIteratorFromMethod. */
                locals[TA_ITERATE_TARGET] = ta_object_type(ta_tag_kind(at.value.bits)) ? at.value : locals[TA_ITERATE_THROWN];
                locals[TA_ITERATE_THROWN] = undefined;
                return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_ITERATE_VALUE], locals[TA_ITERATE_SOURCE], NULL, 0,
                    ta_iterate_step(at.mode, TA_ITERATE_ITERATOR)});
            case TA_ITERATE_AF_LIKE: /* An array-like object: ToObject, then its length. */
                if (!ta_object_type(ta_tag_kind(locals[TA_ITERATE_SOURCE].bits))) {
                    if (!ta_box_object(state, locals[TA_ITERATE_SOURCE], TA_BOX_TO_OBJECT)) return false;
                    locals[TA_ITERATE_SOURCE] = ta_pop_slot(state);
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_SOURCE], ta_iterate_key(TA_FIELD_LENGTH),
                    ta_iterate_step(at.mode, TA_ITERATE_AF_LIKE_LENGTH), &at.value});
                at.phase = TA_ITERATE_AF_LIKE_LENGTH;
                break;
            case TA_ITERATE_AF_LIKE_LENGTH: { /* ToLength; A = Construct(C, « len »). */
                ta_binary64 length = at.value;
                if (ta_tag_kind(length.bits) != TA_NUMBER && !ta_to_numeric(state, &length)) return false;
                if (ta_tag_kind(length.bits) == TA_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a BigInt to a Number");
                double n = length.number != length.number || length.number <= 0 ? 0 : ta_round_integral(TA_OP_F64_TRUNC, length.number);
                if (n > 9007199254740991.0) n = 9007199254740991.0;
                if (!ta_from_set_part(state, driver, (ta_from_slot){TA_FROM_LENGTH, ta_iterate_number(n)})) return false;
                return ta_from_construct(state, driver, &(ta_iterate_at){at.mode, TA_ITERATE_AF_LIKE_MADE, ta_iterate_number(n)});
            }
            case TA_ITERATE_AF_LIKE_MADE:
                locals[TA_ITERATE_TARGET] = ta_object_type(ta_tag_kind(at.value.bits)) ? at.value : locals[TA_ITERATE_THROWN];
                locals[TA_ITERATE_THROWN] = undefined;
                at.phase = TA_ITERATE_AF_LIKE_GET;
                continue;
            case TA_ITERATE_AF_LIKE_GET:
                if (locals[TA_ITERATE_KEY].number >= ta_from_part(state, driver, TA_FROM_LENGTH).number) {
                    at.phase = TA_ITERATE_AF_LENGTH;
                    continue;
                }
                if (++indices > TA_VISIT_SKIP) { /* This step's share: the run loop resumes at a safe point. */
                    ta_driver_continue(driver, ta_iterate_step(at.mode, TA_ITERATE_AF_LIKE_GET));
                    return true;
                }
                got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_ITERATE_SOURCE], locals[TA_ITERATE_KEY],
                    ta_iterate_step(at.mode, TA_ITERATE_AF_LIKE_GOT), &at.value});
                at.phase = TA_ITERATE_AF_LIKE_GOT;
                break;
            case TA_ITERATE_AF_NATIVE: return ta_from_native(state, driver);
            case TA_ITERATE_AF_LIKE_GOT: {
                ta_binary64 mapfn = ta_from_part(state, driver, TA_FROM_MAPFN);
                ta_from_mapping mapping = {at.value, false};
                if (!ta_from_fast_map(state, driver, &mapping)) return false;
                if (mapping.mapped) {
                    at.value = mapping.value;
                } else if (ta_tag_kind(mapfn.bits) != TA_VOID) {
                    const ta_binary64 arguments[2] = {at.value, locals[TA_ITERATE_KEY]};
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){mapfn, ta_from_part(state, driver, TA_FROM_THIS), arguments, 2,
                        ta_iterate_step(at.mode, TA_ITERATE_AF_LIKE_MAPPED)});
                }
            }
            /* fall through */
            case TA_ITERATE_AF_LIKE_MAPPED: {
                if (__builtin_expect(ta_proxy_object(state, locals[TA_ITERATE_TARGET]) != NULL, 0)) {
                    /* A proxy's [[DefineOwnProperty]] is its trap: Object.defineProperty, which throws
                     * where CreateDataPropertyOrThrow does, as a request; then the next index. */
                    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
                    if (!ta_descriptor_object(state, &(ta_descriptor_input){.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE |
                            1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE, .values = {[TA_DESC_VALUE] = at.value,
                            [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}})) return false;
                    const ta_binary64 arguments[3] = {locals[TA_ITERATE_TARGET], locals[TA_ITERATE_KEY], ta_pop_slot(state)};
                    locals[TA_ITERATE_KEY].number += 1;
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_OBJECT_DEFINEPROPERTY),
                        ta_pack_value(TA_VOID, 0), arguments, 3, ta_iterate_step(at.mode, TA_ITERATE_AF_LIKE_GET)});
                }
                ta_from_element element = {at.value, false};
                if (!ta_from_define(state, driver, &element)) return false;
                if (!element.accepted) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot define the array's element");
                at.phase = TA_ITERATE_AF_LIKE_GET;
                continue;
            }
            case TA_ITERATE_AF_LENGTH: { /* Set(A, "length", len, true): a setter is a request. */
                ta_accessor_call plan = {0};
                uint32_t depth = ta_stack_depth(state);
                ta_binary64 length = ta_iterate_number(locals[TA_ITERATE_KEY].number);
                if (!ta_push_slot(state, locals[TA_ITERATE_TARGET]) || !ta_push_slot(state, ta_iterate_key(TA_FIELD_LENGTH)) ||
                    !ta_push_slot(state, length) ||
                    !ta_property_access_plan(state, (ta_property_access_request){TA_INTRINSIC_PROPERTY_WRITE, NULL}, &plan)) return false;
                state->hot.value_count = depth;
                /* A proxy's [[Set]]: Reflect.set as a request, whose false is a TypeError at LENGTH_SET. */
                if (plan.trap) {
                    const ta_binary64 arguments[3] = {locals[TA_ITERATE_TARGET], ta_iterate_key(TA_FIELD_LENGTH), length};
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
                        ta_pack_value(TA_VOID, 0), arguments, 3, ta_iterate_step(at.mode, TA_ITERATE_AF_LENGTH_SET)});
                }
                if (plan.setter && ta_callable(plan.target))
                    return ta_driver_call(state, driver, &(ta_driver_call_spec){plan.target, locals[TA_ITERATE_TARGET], &length, 1,
                        ta_iterate_step(at.mode, TA_ITERATE_AF_LENGTH_SET)});
            }
            /* fall through */
            case TA_ITERATE_AF_LENGTH_SET:
                if (ta_proxy_object(state, locals[TA_ITERATE_TARGET]) && at.value.bits == ta_pack_value(TA_BOOLEAN, 0).bits)
                    return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot set the array's length");
                return ta_driver_return(state, driver, locals[TA_ITERATE_TARGET]);
            default: /* TA_ITERATE_FLAT_CLOSED */
                if (!ta_object_type(ta_tag_kind(at.value.bits)))
                    return ta_iterate_close_error(state, driver, &(ta_iterate_fault){at.mode, {TA_ERROR_TYPEERROR, "The iterator's return result is not an object"}});
                at.phase = TA_ITERATE_RETURN;
                continue;
        }
        if (got == TA_DRIVER_GET_FAILED) return false;
        if (got == TA_DRIVER_GET_REQUESTED) return true;
    }
}

bool ta_iterate_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_ITERATE_PHASES, phase = input->step % TA_ITERATE_PHASES;
    if (mode == 0 || mode >= TA_ITERATE_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) {
        /* What the adder, the callback, an entry's read or a flatMap's inner iterator throws closes the
         * iterator (IfAbruptCloseIterator); what the iterator's own methods throw, what its return
         * throws while closing, and what a normal close throws, does not. */
        if (phase == TA_ITERATE_ADDED || phase == TA_ITERATE_ENTRY_KEY || phase == TA_ITERATE_ENTRY_VALUE || phase == TA_ITERATE_GROUP_KEYED ||
            phase == TA_ITERATE_JOIN_SEPARATOR || phase == TA_ITERATE_JOIN_VALUE || phase == TA_ITERATE_LIMIT ||
            (phase >= TA_ITERATE_FLAT_METHOD && phase <= TA_ITERATE_CONCAT_ITEM))
            return ta_iterate_close(state, driver, &(ta_iterate_at){mode, phase, input->value});
        if (phase == TA_ITERATE_CLOSE_METHOD || phase == TA_ITERATE_CLOSED)
            return ta_iterate_throw(state, driver, &(ta_iterate_at){mode, phase, driver->locals[TA_ITERATE_THROWN]});
        return ta_iterate_throw(state, driver, &(ta_iterate_at){mode, phase, input->value});
    }
    ta_binary64 value = input->value;
    if (input->how == TA_DRIVER_INPUT_STARTED) {
        if (phase == TA_ITERATE_METHOD) value = driver->locals[TA_ITERATE_NEXT];
        else if (phase == TA_ITERATE_ADDER_GOT) value = driver->locals[TA_ITERATE_ADDER]; /* ENTRIES' own adder. */
        else if (phase == TA_ITERATE_ITERATOR) value = driver->locals[TA_ITERATE_SOURCE];
        else if (phase == TA_ITERATE_REFUSED) value = driver->locals[TA_ITERATE_THROWN];
        else if (phase == TA_ITERATE_LIMIT) value = driver->locals[TA_ITERATE_CALLBACK];
    }
    if (ta_iterate_on(state, driver, (ta_iterate_at){mode, phase, value})) return true;
    ta_iterate_complete(state, driver, mode);
    return false;
}

bool ta_iterate_start(ta_tinyscript_executor *state, const ta_iterate_request *request)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), target = request->target;
    unsigned mode = request->mode;
    unsigned phase = request->refused ? TA_ITERATE_REFUSED :
        mode == TA_ITERATE_JOIN && ta_object_type(ta_tag_kind(request->callback.bits)) ? TA_ITERATE_JOIN_CONVERT :
        mode == TA_ITERATE_HELPER_MAKE && ta_object_type(ta_tag_kind(request->callback.bits)) &&
            ((unsigned)request->prototype.number == TA_HELPER_TAKE || (unsigned)request->prototype.number == TA_HELPER_DROP) ? TA_ITERATE_LIMIT :
        mode == TA_ITERATE_CONCAT ? TA_ITERATE_CONCAT_PREP :
        request->direct ? TA_ITERATE_ITERATOR :
        mode == TA_ITERATE_ENTRIES ? TA_ITERATE_ADDER_GOT :
        mode == TA_ITERATE_SET || mode == TA_ITERATE_MAP ? TA_ITERATE_ADDER_READ :
        mode >= TA_ITERATE_HELPER_MAP ? TA_ITERATE_ENTER : mode == TA_ITERATE_WRAP_NEXT ? TA_ITERATE_STEP :
        mode == TA_ITERATE_WRAP_RETURN ? TA_ITERATE_RETURN :
        ta_tag_kind(request->method.bits) != TA_VOID ? TA_ITERATE_METHOD : TA_ITERATE_START;
    if (mode == TA_ITERATE_COLLECT || mode == TA_ITERATE_TYPED || mode == TA_ITERATE_PARAMS || mode == TA_ITERATE_JOIN ||
        mode == TA_ITERATE_LIST_FORMAT || mode == TA_ITERATE_CONCAT) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        target = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_ITERATE_SOURCE - 1] = request->iterable, [TA_ITERATE_NEXT - 1] = request->method, [TA_ITERATE_TARGET - 1] = target,
        [TA_ITERATE_ADDER - 1] = mode == TA_ITERATE_TYPED ? ta_iterate_number(request->type) : request->callback,
        [TA_ITERATE_VALUE - 1] = undefined, [TA_ITERATE_KEY - 1] = request->prototype,
        [TA_ITERATE_THROWN - 1] = request->refused ? request->refusal : undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_ITERATE, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_iterate_step(mode, phase));
    return true;
}

/* Iterator.concat(...items) (27.1.3.2.2): each item an object whose @@iterator, read in order on the
 * iteration driver (so getters and proxies run), is callable; a helper of the items and their methods. */
static bool ta_iterator_concat(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    ta_binary64 args = ta_pop_slot(state);
    state->hot.value_count = call->base;
    return ta_iterate_start(state, &(ta_iterate_request){.iterable = args, .method = undefined, .target = undefined,
        .prototype = ta_iterate_number(0), .callback = undefined, .mode = TA_ITERATE_CONCAT, .truth_result = call->truth_result});
}

bool ta_array_from_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 items = call->count ? call->frame[2] : undefined, mapfn = call->count > 1 ? call->frame[3] : undefined;
    ta_binary64 option = call->count > 2 ? call->frame[4] : undefined;
    if (ta_tag_kind(mapfn.bits) != TA_VOID && !ta_callable(mapfn)) return ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    const ta_binary64 parts[TA_FROM_PARTS] = {call->frame[0], mapfn, option, ta_iterate_number(0)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){parts, TA_FROM_PARTS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    /* A plain array from items whose iteration is built in: their iterator is stepped in C
     * (ta_from_native). Any other @@iterator found is taken as read. */
    ta_builtin_iteration builtin = {undefined, undefined};
    if (ta_from_makes_array(call->frame[0]) && !ta_builtin_iterator(state, items, &builtin)) return false;
    if (ta_tag_kind(builtin.iterator.bits) != TA_VOID) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        ta_binary64 target = ta_pack_value(TA_ARRAY, ta_pop(state));
        state->hot.value_count = call->base;
        if (!ta_iterate_start(state, &(ta_iterate_request){.iterable = builtin.iterator, .method = undefined, .target = target,
                .prototype = ta_iterate_number(0), .callback = record, .mode = TA_ITERATE_ARRAY_FROM, .direct = true,
                .truth_result = call->truth_result})) return false;
        ta_driver_continue(ta_frame_top(state), ta_iterate_step(TA_ITERATE_ARRAY_FROM, TA_ITERATE_AF_NATIVE));
        return true;
    }
    state->hot.value_count = call->base;
    return ta_iterate_start(state, &(ta_iterate_request){.iterable = items, .method = builtin.method, .target = undefined,
        .prototype = ta_iterate_number(0), .callback = record, .mode = TA_ITERATE_ARRAY_FROM, .truth_result = call->truth_result});
}

/* Array.of with a this that is a constructor other than Array (23.1.2.3): Array.from's array-like
 * steps over the arguments, kept in an array no guest code sees: Construct(C, « len »), each
 * CreateDataPropertyOrThrow, then Set(A, "length", len, true). */
bool ta_array_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    ta_binary64 items = ta_pop_slot(state);
    const ta_binary64 parts[TA_FROM_PARTS] = {call->frame[0], undefined, undefined, ta_iterate_number(0)};
    if (!ta_push_slot(state, items) || !ta_array_from_arguments(state, (ta_native_arguments){parts, TA_FROM_PARTS}, false)) return false;
    ta_binary64 record = ta_pop_slot(state);
    state->hot.value_count = call->base;
    if (!ta_iterate_start(state, &(ta_iterate_request){.iterable = items, .method = undefined, .target = undefined,
            .prototype = ta_iterate_number(0), .callback = record, .mode = TA_ITERATE_ARRAY_FROM, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_iterate_step(TA_ITERATE_ARRAY_FROM, TA_ITERATE_AF_LIKE));
    return true;
}

bool ta_visit_of_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    /* %TypedArray%.of with a constructor of the program's (23.2.2.2): TypedArrayCreateFromConstructor(C,
     * « len »), then Set of each item, as from's steps over the items' list. */
    ta_binary64 constructor = call->frame[0], undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_require_constructor(state, constructor) ||
        !ta_array_from_arguments(state, (ta_native_arguments){call->frame + 2, call->count}, false)) return false;
    ta_binary64 items = ta_pop_slot(state);
    state->hot.value_count = call->base;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = items, [TA_VISIT_CALLBACK - 1] = undefined, [TA_VISIT_THIS - 1] = undefined,
        [TA_VISIT_LENGTH - 1] = {.number = call->count}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = undefined,
        [TA_VISIT_VALUE - 1] = constructor,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = call->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_FROM, TA_VISIT_CREATE));
    return true;
}

bool ta_sum_precise_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), items = call->count ? call->frame[2] : undefined;
    ta_builtin_iteration builtin = {undefined, undefined};
    if (!ta_builtin_iterator(state, items, &builtin) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 partials = ta_pack_value(TA_ARRAY, ta_pop(state));
    bool native = ta_tag_kind(builtin.iterator.bits) != TA_VOID; /* Stepped in C (ta_iterate_native). */
    state->hot.value_count = call->base;
    if (!ta_iterate_start(state, &(ta_iterate_request){.iterable = native ? builtin.iterator : items, .method = builtin.method,
            .target = partials, .prototype = ta_iterate_number(0), .callback = ta_iterate_number(TA_SUM_EMPTY), .mode = TA_ITERATE_SUM,
            .direct = native, .truth_result = call->truth_result})) return false;
    if (native) {
        ta_frame_top(state)->locals[TA_ITERATE_NEXT] = undefined;
        ta_driver_continue(ta_frame_top(state), ta_iterate_step(TA_ITERATE_SUM, TA_ITERATE_NATIVE_STEP));
    }
    return true;
}

bool ta_group_by_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 items = call->count ? call->frame[2] : undefined, callback = call->count > 1 ? call->frame[3] : undefined;
    uint8_t kind = ta_tag_kind(items.bits);
    if (kind == TA_VOID || kind == TA_NULL) return ta_language_error(state, TA_ERROR_TYPEERROR, "groupBy requires an iterable");
    if (!ta_callable(callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    bool map = call->id == TA_NATIVE_STATIC_MAP_GROUPBY;
    if (map ? !ta_map_instruction(state, TA_INTRINSIC_MAP_NEW) : !ta_new_record(state, NULL, NULL)) return false;
    ta_binary64 target = ta_pack_value(map ? TA_MAP : TA_RECORD, ta_pop(state));
    state->hot.value_count = call->base;
    return ta_iterate_start(state, &(ta_iterate_request){.iterable = items, .method = undefined, .target = target,
        .prototype = ta_iterate_number(0), .callback = callback, .refusal = undefined,
        .mode = map ? TA_ITERATE_GROUP_MAP : TA_ITERATE_GROUP_OBJECT, .truth_result = call->truth_result});
}

/* Iterator.prototype's methods (27.1.4) and %IteratorHelperPrototype%'s next and return (27.1.2.1):
 * the receiver and the arguments checked here, then the iteration driver. An argument refused closes
 * the receiver with its error, on the driver too. */
bool ta_iterator_method_start(ta_tinyscript_executor *state, const ta_iterator_method *call)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0), receiver = call->frame[0];
    ta_binary64 first = call->count ? call->frame[2] : undefined;
    uint32_t id = call->id;
    if (id == TA_NATIVE_ITERATOR_WRAP_NEXT || id == TA_NATIVE_ITERATOR_WRAP_RETURN) { /* 27.1.3.2.1.1, 27.1.3.2.1.2 */
        uint64_t *slots = ta_iterator_helper_slots(state, receiver);
        if (!slots || (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number != TA_HELPER_WRAP)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "WrapForValidIteratorPrototype method called on an incompatible receiver");
        state->hot.value_count = call->base;
        return ta_iterate_start(state, &(ta_iterate_request){.iterable = {.bits = slots[TA_HELPER_UNDERLYING]}, .method = {.bits = slots[TA_HELPER_NEXT]},
            .target = undefined, .prototype = undefined, .callback = undefined,
            .mode = id == TA_NATIVE_ITERATOR_WRAP_NEXT ? TA_ITERATE_WRAP_NEXT : TA_ITERATE_WRAP_RETURN, .truth_result = call->truth_result});
    }
    if (id == TA_NATIVE_STATIC_ITERATOR_FROM) { /* 27.1.3.2.1: GetIteratorFlattenable(O, iterate-string-primitives). */
        uint8_t kind = ta_tag_kind(first.bits);
        if (kind != TA_STRING && !ta_object_type(kind))
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.from requires an object or a string");
        state->hot.value_count = call->base;
        return ta_iterate_start(state, &(ta_iterate_request){.iterable = first, .method = undefined, .target = undefined,
            .prototype = undefined, .callback = undefined, .mode = TA_ITERATE_FROM, .truth_result = call->truth_result});
    }
    if (id == TA_NATIVE_STATIC_ITERATOR_CONCAT) return ta_iterator_concat(state, call);
    if (id == TA_NATIVE_ITERATOR_HELPER_NEXT || id == TA_NATIVE_ITERATOR_HELPER_RETURN) {
        uint64_t *slots = ta_iterator_helper_slots(state, receiver);
        if (slots && (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number == TA_HELPER_WRAP) slots = NULL;
        if (!slots) return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator helper method called on an incompatible receiver");
        unsigned now = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_STATE]}).number;
        if (now == TA_HELPER_RUNNING) return ta_language_error(state, TA_ERROR_TYPEERROR, "Generator is already running");
        if (now == TA_HELPER_COMPLETED) {
            state->hot.value_count = call->base;
            if (!ta_iteration_result(state, undefined, true)) return false;
            return ta_push_slot(state, ta_pack_value(TA_RECORD, ta_pop(state))) && (!call->truth_result || ta_boolean_result(state));
        }
        unsigned kind = (unsigned)((ta_binary64){.bits = slots[TA_HELPER_KIND]}).number;
        if (kind == TA_HELPER_ZIP) return ta_zip_resume(state, call); /* zip.c */
        slots[TA_HELPER_STATE] = ta_iterate_number(TA_HELPER_RUNNING).bits;
        state->hot.value_count = call->base;
        return ta_iterate_start(state, &(ta_iterate_request){.iterable = {.bits = slots[TA_HELPER_UNDERLYING]}, .method = {.bits = slots[TA_HELPER_NEXT]},
            .target = receiver, .prototype = undefined, .callback = {.bits = slots[TA_HELPER_CALLBACK]},
            .mode = id == TA_NATIVE_ITERATOR_HELPER_RETURN ? TA_ITERATE_HELPER_RETURN : TA_ITERATE_HELPER_MAP + kind - TA_HELPER_MAP,
            .truth_result = call->truth_result});
    }
    if (!ta_object_type(ta_tag_kind(receiver.bits)))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Iterator.prototype method called on a value that is not an object");
    ta_iterate_request request = {.iterable = receiver, .method = undefined, .target = undefined, .prototype = ta_iterate_number(0),
        .callback = first, .direct = true, .truth_result = call->truth_result};
    ta_iterate_error refusal = {TA_ERROR_TYPEERROR, NULL};
    switch (id) {
        case TA_NATIVE_PROTO_ITERATOR_MAP: case TA_NATIVE_PROTO_ITERATOR_FILTER: case TA_NATIVE_PROTO_ITERATOR_FLATMAP:
            request.mode = TA_ITERATE_HELPER_MAKE;
            request.prototype = ta_iterate_number(id == TA_NATIVE_PROTO_ITERATOR_MAP ? TA_HELPER_MAP :
                id == TA_NATIVE_PROTO_ITERATOR_FILTER ? TA_HELPER_FILTER : TA_HELPER_FLATMAP);
            if (!ta_callable(first)) refusal.message = "The iterator helper's argument is not a function";
            break;
        case TA_NATIVE_PROTO_ITERATOR_TAKE: case TA_NATIVE_PROTO_ITERATOR_DROP: {
            /* ToNumber, then ToIntegerOrInfinity: a RangeError for NaN, a negative limit or one past 2^53 - 1. */
            request.mode = TA_ITERATE_HELPER_MAKE;
            request.prototype = ta_iterate_number(id == TA_NATIVE_PROTO_ITERATOR_TAKE ? TA_HELPER_TAKE : TA_HELPER_DROP);
            ta_binary64 limit = first;
            uint8_t kind = ta_tag_kind(limit.bits);
            if (kind == TA_SYMBOL || kind == TA_BIGINT) {
                refusal.message = "Cannot convert the limit to a number";
                break;
            }
            if (ta_object_type(kind)) break; /* Its ToNumber is the driver's first request (TA_ITERATE_LIMIT). */
            if (kind != TA_NUMBER && !ta_to_numeric(state, &limit)) return false;
            double integer;
            const char *range = ta_iterate_limit(limit.number, &integer);
            if (range) refusal = (ta_iterate_error){TA_ERROR_RANGEERROR, range};
            request.callback = ta_iterate_number(integer);
            break;
        }
        case TA_NATIVE_PROTO_ITERATOR_REDUCE:
            request.mode = TA_ITERATE_REDUCE;
            if (call->count > 1) request.target = call->frame[3];
            else request.prototype = ta_iterate_number(-1);
            if (!ta_callable(first)) refusal.message = "The reducer is not a function";
            break;
        case TA_NATIVE_PROTO_ITERATOR_TOARRAY: request.mode = TA_ITERATE_COLLECT; break;
        case TA_NATIVE_PROTO_ITERATOR_INCLUDES: {
            /* skippedElements is not converted: undefined, +Infinity or an integral Number from 0 to
             * 2^53 - 1; any other closes the iterator, with a RangeError when out of range. */
            request.mode = TA_ITERATE_INCLUDES;
            request.target = ta_pack_value(TA_BOOLEAN, 0);
            ta_binary64 skipped = call->count > 1 ? call->frame[3] : undefined;
            double count = 0;
            if (ta_tag_kind(skipped.bits) != TA_VOID) {
                bool number = ta_tag_kind(skipped.bits) == TA_NUMBER;
                count = number ? skipped.number : 0;
                bool finite = count - count == 0;
                if (!number || count != count || (finite && ta_round_integral(TA_OP_F64_TRUNC, count) != count))
                    refusal.message = "skippedElements must be an integral number";
                else if (count < 0 || (finite && count > 9007199254740991.0))
                    refusal = (ta_iterate_error){TA_ERROR_RANGEERROR, "skippedElements must be an integer from 0 to 2^53 - 1"};
            }
            request.prototype = ta_iterate_number(count + 0.0);
            break;
        }
        case TA_NATIVE_PROTO_ITERATOR_CHUNKS: case TA_NATIVE_PROTO_ITERATOR_WINDOWS: {
            /* The size is not converted: an integral Number from 1 to 2^32 - 1, else a TypeError, or a
             * RangeError when out of range; windows' undersized is "only-full" (undefined) or
             * "allow-partial", kept as a negative size. A refusal closes the iterator before next is read. */
            bool windows = id == TA_NATIVE_PROTO_ITERATOR_WINDOWS;
            request.mode = TA_ITERATE_HELPER_MAKE;
            request.prototype = ta_iterate_number(windows ? TA_HELPER_WINDOWS : TA_HELPER_CHUNKS);
            double size = ta_tag_kind(first.bits) == TA_NUMBER ? first.number : 0;
            bool partial = false;
            if (ta_tag_kind(first.bits) != TA_NUMBER || size - size != 0 || ta_round_integral(TA_OP_F64_TRUNC, size) != size) /* NaN and ±Infinity too. */
                refusal.message = "The size must be an integral number";
            else if (size < 1 || size > 4294967295.0)
                refusal = (ta_iterate_error){TA_ERROR_RANGEERROR, "The size must be an integer from 1 to 2^32 - 1"};
            else if (windows && call->count > 1 && ta_tag_kind(call->frame[3].bits) != TA_VOID) {
                ta_binary64 undersized = call->frame[3];
                bool text = ta_tag_kind(undersized.bits) == TA_STRING;
                partial = text && ta_string_is(state, undersized, "allow-partial");
                if (!partial && !(text && ta_string_is(state, undersized, "only-full")))
                    refusal.message = "undersized must be \"only-full\" or \"allow-partial\"";
            }
            request.callback = ta_iterate_number(partial ? -size : size);
            break;
        }
        case TA_NATIVE_PROTO_ITERATOR_JOIN: {
            /* The separator: a comma for undefined, ToString of a primitive now; an object's is the
             * driver's first request, before next is read. A symbol's TypeError closes the iterator. */
            request.mode = TA_ITERATE_JOIN;
            uint8_t kind = ta_tag_kind(first.bits);
            if (kind == TA_VOID) request.callback = ta_pack_value(TA_STRING, (double)INT32_MIN + 1 + ',');
            else if (kind == TA_SYMBOL) refusal.message = "Cannot convert a Symbol to a string";
            else if (kind != TA_STRING && !ta_object_type(kind)) {
                if (!ta_value_string(state, first)) return false;
                request.callback = ta_pack_value(TA_STRING, ta_pop(state));
            }
            break;
        }
        default:
            request.mode = id == TA_NATIVE_PROTO_ITERATOR_FOREACH ? TA_ITERATE_FOREACH : id == TA_NATIVE_PROTO_ITERATOR_SOME ? TA_ITERATE_SOME :
                id == TA_NATIVE_PROTO_ITERATOR_EVERY ? TA_ITERATE_EVERY : TA_ITERATE_FIND;
            if (!ta_callable(first)) refusal.message = "The callback is not a function";
            break;
    }
    if (refusal.message) {
        if (!ta_iterate_error_value(state, &refusal, &request.refusal)) return false;
        request.refused = true;
    }
    state->hot.value_count = call->base;
    return ta_iterate_start(state, &request);
}

bool ta_visit_from_start(ta_tinyscript_executor *state, const ta_typed_from *from, bool *started)
{
    *started = false;
    ta_binary64 constructor = from->constructor, mapfn = from->mapfn;
    bool intrinsic = ta_tag_kind(constructor.bits) == TA_NATIVE && ta_typedarray_type((uint32_t)ta_unpack_scalar(constructor)) >= 0;
    bool mapping = ta_tag_kind(mapfn.bits) != TA_VOID;
    if (!intrinsic && !ta_require_constructor(state, constructor)) return false;
    if (mapping && !ta_callable(mapfn)) return ta_language_error(state, TA_ERROR_TYPEERROR, "mapFn is not a function");
    /* The native copies an array, a typed array or an array-like object into an intrinsic constructor's array. */
    if (intrinsic && !mapping && ta_tag_kind(from->source.bits) != TA_STRING && !ta_typed_iterates(state, from->source)) return true;
    state->hot.value_count = from->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = from->source, [TA_VISIT_CALLBACK - 1] = mapfn, [TA_VISIT_THIS - 1] = from->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = undefined,
        [TA_VISIT_VALUE - 1] = constructor,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = from->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_FROM, TA_VISIT_FROM_START));
    *started = true;
    return true;
}

/* ---- The sort driver, TA_DRIVER_SORT ----
 *
 * SortIndexedProperties with a comparator (23.1.3.30.1, 23.2.3.29) as a bottom-up merge sort,
 * stable as the standard requires: every comparison is the comparator's call, a request, or a
 * transactional fast call (ta_run_fast_function) when the comparator is a loop-free fast_entry
 * function; a copy without a comparison costs a step for at most TA_VISIT_SKIP of them. The values
 * were read before the driver started, so the receiver is not read while sorting; the sorted values
 * are written once at the end (a typed array's write after its buffer was detached does nothing).
 *
 * The operands: the object written at the end (sort's receiver, or toSorted's new array), the
 * comparator, the values to merge from (an array), the array merged into, the width of the runs
 * being merged, and the left and right runs' cursors. A run of 2 * width starting at s merges
 * [s, s + width) and [s + width, s + 2 * width), cut at the length; s is the left cursor rounded down
 * to a multiple of 2 * width, and the next value goes to left + right - (s + width). For an array the
 * object is [the array written, its length, the count of its undefined values]: those were left out
 * of the values and are written after them, and sort deletes the indices past them (its holes). */
enum { TA_SORT_OBJECT = 1, TA_SORT_COMPARE, TA_SORT_FROM, TA_SORT_INTO, TA_SORT_WIDTH, TA_SORT_LEFT, TA_SORT_RIGHT };
/* A receiver that is no plain array (ta_sort_read) is read before the merge, with the object its
 * receiver, the values being collected, and these: its length, the next index, and the count of
 * undefined values. sort's writes (ta_sort_write) keep the next index in the left cursor. */
enum { TA_SORT_READ_LENGTH = TA_SORT_WIDTH, TA_SORT_READ_INDEX = TA_SORT_LEFT, TA_SORT_READ_UNDEFINEDS = TA_SORT_RIGHT };
/* A phase: the merge, the comparator's answer; such a receiver's length read, its value and its
 * ToNumber, the next index, its HasProperty and its Get answered; a write's and a delete's answer. */
enum {
    TA_SORT_MERGE, TA_SORT_COMPARED, TA_SORT_LENGTH_GET, TA_SORT_LENGTH_GOT, TA_SORT_LENGTH_NUMBER, TA_SORT_ELEMENT,
    TA_SORT_ELEMENT_HAS, TA_SORT_ELEMENT_GOT, TA_SORT_WRITTEN, TA_SORT_DELETED, TA_SORT_KEY, TA_SORT_KEYED, TA_SORT_PHASES = 16
};
/* Without a comparator the comparator operand says how values compare: undefined before the merge
 * looks at them, null when each is compared by its string in C, false while each value is keyed by
 * its string (an object's a request of String, its conversion guest code), true once the values
 * are [string, value] pairs compared by their strings (the left cursor the value keyed meanwhile). */

static uint32_t ta_sort_step(unsigned mode, unsigned phase)
{
    return mode * TA_SORT_PHASES + phase;
}

/* An element of a dense array the driver made, written in place. */
typedef struct { ta_binary64 array; uint32_t index; ta_binary64 value; } ta_sort_slot;

static bool ta_sort_put(ta_tinyscript_executor *state, const ta_sort_slot *slot)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(slot->array));
    ta_array *writable = array ? ta_writable_array(state, array, ta_unpack_scalar(slot->array)) : NULL;
    if (!writable || !writable->elements.dense || slot->index >= writable->elements.size) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    writable->elements.values[slot->index] = slot->value.bits;
    return true;
}

static ta_binary64 ta_sort_at(const ta_tinyscript_executor *state, ta_binary64 list, uint32_t index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return (ta_binary64){.bits = array && array->elements.dense && index < array->elements.size ?
        array->elements.values[index] : ta_pack_value(TA_VOID, 0).bits};
}

static uint32_t ta_sort_count(const ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return array ? array->elements.size : 0;
}

/* sort's writes to a receiver that is no plain array, from the index in the left cursor: Set(obj, j,
 * value, true) of each sorted value, then of each undefined value, then DeletePropertyOrThrow of
 * each index up to the length, each a request of Reflect.set or Reflect.deleteProperty whose false
 * is a TypeError (TA_SORT_WRITTEN, TA_SORT_DELETED). */
static bool ta_sort_write(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, record = locals[TA_SORT_OBJECT], values = locals[TA_SORT_FROM];
    ta_binary64 target = ta_sort_at(state, record, 0);
    double total = ta_sort_at(state, record, 1).number, written = ta_sort_count(state, values) + ta_sort_at(state, record, 2).number;
    double index = locals[TA_SORT_LEFT].number;
    if (index >= total) return ta_driver_return(state, driver, target);
    if (index < written) {
        const ta_binary64 arguments[3] = {target, {.number = index}, ta_sort_at(state, values, (uint32_t)index)};
        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_SET),
            ta_pack_value(TA_VOID, 0), arguments, 3, ta_sort_step(TA_SORT_ARRAYLIKE, TA_SORT_WRITTEN)});
    }
    const ta_binary64 arguments[2] = {target, {.number = index}};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY),
        ta_pack_value(TA_VOID, 0), arguments, 2, ta_sort_step(TA_SORT_ARRAYLIKE, TA_SORT_DELETED)});
}

/* The values sorted: written to the object, then the undefined values and the holes of an array. */
static bool ta_sort_finish(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals, object = locals[TA_SORT_OBJECT], values = locals[TA_SORT_FROM];
    uint32_t count = ta_sort_count(state, values);
    if (mode == TA_SORT_ARRAYLIKE) {
        locals[TA_SORT_LEFT].number = 0;
        return ta_sort_write(state, driver);
    }
    if (mode == TA_SORT_TYPED || mode == TA_SORT_TYPED_COPY) {
        for (uint32_t index = 0; index < count; ++index)
            if (!ta_typed_write(state, &(ta_typed_slot){object, index, ta_sort_at(state, values, index)})) return false;
        return ta_driver_return(state, driver, object);
    }
    /* An array: [the array written, its length, its undefined values' count]. The sorted values, then
     * the undefined values, then for sort the holes deleted. */
    uint32_t total = (uint32_t)ta_sort_at(state, object, 1).number, undefineds = (uint32_t)ta_sort_at(state, object, 2).number;
    object = ta_sort_at(state, object, 0);
    for (uint32_t index = 0; index < total; ++index) {
        ta_binary64 value = index < count ? ta_sort_at(state, values, index) : ta_pack_value(TA_VOID, 0);
        if (index >= count + undefineds) {
            /* sort: DeletePropertyOrThrow of each index past the values (the receiver is a plain array,
             * whose index a comparator may have made non-configurable: a TypeError). */
            if (!ta_delete_property(state, (ta_property_query){object, ta_pack_value(TA_NUMBER, index)}, true)) return false;
            ta_drop(state, 1);
            continue;
        }
        if (!ta_push_slot(state, object) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) || !ta_push_slot(state, value) ||
            !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return ta_driver_return(state, driver, object);
}

/* The comparison's outcome: the right value goes first when the comparator answered more than 0. */
static bool ta_sort_take(ta_tinyscript_executor *state, ta_frame *driver, bool right)
{
    ta_binary64 *locals = driver->locals;
    double width = locals[TA_SORT_WIDTH].number, left = locals[TA_SORT_LEFT].number, at = locals[TA_SORT_RIGHT].number;
    double start = (double)(uint64_t)(left / (2 * width)) * 2 * width;
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    double middle = start + width < count ? start + width : count;
    uint32_t from = (uint32_t)(right ? at : left);
    if (!ta_sort_put(state, &(ta_sort_slot){locals[TA_SORT_INTO], (uint32_t)(left + at - middle), ta_sort_at(state, locals[TA_SORT_FROM], from)}))
        return false;
    locals[right ? TA_SORT_RIGHT : TA_SORT_LEFT].number += 1;
    return true;
}

/* The comparator's answer as a number: ToNumber, NaN as +0. */
static bool ta_sort_answer(ta_tinyscript_executor *state, ta_binary64 value, bool *right)
{
    double number = value.number;
    if (ta_tag_kind(value.bits) != TA_NUMBER) {
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        number = ta_pop(state);
    }
    *right = number > 0;
    return true;
}

/* SortCompare without a comparator (23.1.3.30.2): whether y's string orders before x's by UTF-16
 * code units, the right one taken first then. A symbol is a TypeError; an object's string is its
 * native conversion (a guest toString is refused). */
static bool ta_sort_default(ta_tinyscript_executor *state, const ta_binary64 pair[2], bool *later)
{
    ta_string_view text[2];
    for (unsigned i = 0; i < 2; ++i) {
        if (ta_tag_kind(pair[i].bits) == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (!ta_value_string(state, pair[i])) return false;
        if (!ta_string_view_at(state, ta_pop(state), &text[i])) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    size_t common = text[0].units.length < text[1].units.length ? text[0].units.length : text[1].units.length;
    for (size_t i = 0; i < common; i += 2) {
        unsigned x = text[0].units.data[i] | (unsigned)text[0].units.data[i + 1] << 8, y = text[1].units.data[i] | (unsigned)text[1].units.data[i + 1] << 8;
        if (x != y) { *later = y < x; return true; }
    }
    *later = text[1].units.length < text[0].units.length;
    return true;
}

/* The value keyed by its string: FROM's element at the left cursor becomes [string, value]. */
static bool ta_sort_pair(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 string)
{
    ta_binary64 *locals = driver->locals;
    uint32_t index = (uint32_t)locals[TA_SORT_LEFT].number;
    const ta_binary64 pair[2] = {string, ta_sort_at(state, locals[TA_SORT_FROM], index)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){pair, 2}, false)) return false;
    if (!ta_sort_put(state, &(ta_sort_slot){locals[TA_SORT_FROM], index, ta_pop_slot(state)})) return false;
    locals[TA_SORT_LEFT].number += 1;
    return true;
}

static bool ta_sort_merge(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);

/* SortCompare's ToString of each value without a comparator, done once per value before the merge
 * when one of them is an object: an object's a request of String, which may call its toString or
 * Symbol.toPrimitive; a primitive keys itself (a Symbol a TypeError). */
static bool ta_sort_key(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    for (unsigned keyed = 0;; ++keyed) {
        uint32_t index = (uint32_t)locals[TA_SORT_LEFT].number;
        if (index >= count) {
            locals[TA_SORT_COMPARE] = ta_pack_value(TA_BOOLEAN, 1);
            locals[TA_SORT_LEFT].number = 0;
            return ta_sort_merge(state, driver, mode);
        }
        if (keyed == TA_VISIT_SKIP) {
            ta_driver_continue(driver, ta_sort_step(mode, TA_SORT_KEY));
            return true;
        }
        ta_binary64 value = ta_sort_at(state, locals[TA_SORT_FROM], index);
        uint8_t kind = ta_tag_kind(value.bits);
        if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
        if (ta_object_type(kind))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_STRING), ta_pack_value(TA_VOID, 0),
                &value, 1, ta_sort_step(mode, TA_SORT_KEYED)});
        if (!ta_sort_pair(state, driver, value)) return false; /* A primitive is its own key: the merge converts it in C. */
    }
}

/* Without a comparator, the first merge step looks at the values: an object among two or more keys
 * them all by their strings first (ta_sort_key); else each comparison converts in C. */
static bool ta_sort_order(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    for (uint32_t index = 0; count > 1 && index < count; ++index)
        if (ta_object_type(ta_tag_kind(ta_sort_at(state, locals[TA_SORT_FROM], index).bits))) {
            locals[TA_SORT_COMPARE] = ta_pack_value(TA_BOOLEAN, 0);
            locals[TA_SORT_LEFT].number = 0;
            return ta_sort_key(state, driver, mode);
        }
    locals[TA_SORT_COMPARE] = ta_pack_value(TA_NULL, 0);
    return ta_sort_merge(state, driver, mode);
}

/* The merge done with keyed values: each pair becomes its value again. */
static bool ta_sort_unkey(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, from = locals[TA_SORT_FROM];
    uint32_t count = ta_sort_count(state, from);
    for (uint32_t index = 0; index < count; ++index)
        if (!ta_sort_put(state, &(ta_sort_slot){from, index, ta_sort_at(state, ta_sort_at(state, from, index), 1)})) return false;
    locals[TA_SORT_COMPARE] = ta_pack_value(TA_NULL, 0);
    return true;
}

static bool ta_sort_merge(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals;
    if (ta_tag_kind(locals[TA_SORT_COMPARE].bits) == TA_VOID) return ta_sort_order(state, driver, mode);
    const ta_prepared_function *fast = ta_visit_fast_function(state, locals[TA_SORT_COMPARE]);
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    bool keyed = ta_tag_kind(locals[TA_SORT_COMPARE].bits) == TA_BOOLEAN;
    for (unsigned copies = 0;; ++copies) {
        double width = locals[TA_SORT_WIDTH].number;
        if (width >= count) return (!keyed || ta_sort_unkey(state, driver)) && ta_sort_finish(state, driver, mode);
        if (copies == TA_VISIT_SKIP) {
            ta_driver_continue(driver, ta_sort_step(mode, TA_SORT_MERGE));
            return true;
        }
        double left = locals[TA_SORT_LEFT].number, right = locals[TA_SORT_RIGHT].number;
        double start = (double)(uint64_t)(left / (2 * width)) * 2 * width;
        double middle = start + width < count ? start + width : count, end = start + 2 * width < count ? start + 2 * width : count;
        if (left < middle && right < end) {
            ta_binary64 arguments[2] = {ta_sort_at(state, locals[TA_SORT_FROM], (uint32_t)left), ta_sort_at(state, locals[TA_SORT_FROM], (uint32_t)right)};
            if (!ta_callable(locals[TA_SORT_COMPARE])) {
                bool later;
                if (keyed) arguments[0] = ta_sort_at(state, arguments[0], 0), arguments[1] = ta_sort_at(state, arguments[1], 0);
                if (!ta_sort_default(state, arguments, &later) || !ta_sort_take(state, driver, later)) return false;
                copies = 0;
                continue;
            }
            if (fast && state->native.journal.fuel >= 4) {
                ta_cell_undo_log undo = {0};
                uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
                ta_fast_call call = {.callee = locals[TA_SORT_COMPARE], .receiver = ta_pack_value(TA_VOID, 0), .arguments = arguments,
                    .count = 2, .budget = limit, .undo = &undo};
                if (ta_visit_run_fast(state, fast, &call)) {
                    state->native.journal.fuel -= (uint64_t)call.cost + 2;
                    if (ta_object_type(ta_tag_kind(call.result.bits)))
                        return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                            ta_pack_value(TA_VOID, 0), &call.result, 1, ta_sort_step(mode, TA_SORT_COMPARED)});
                    bool later;
                    if (!ta_sort_answer(state, call.result, &later) || !ta_sort_take(state, driver, later)) return false;
                    copies = 0;
                    continue;
                }
                if (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error) return false;
            }
            return ta_driver_call(state, driver, &(ta_driver_call_spec){locals[TA_SORT_COMPARE], ta_pack_value(TA_VOID, 0), arguments, 2,
                ta_sort_step(mode, TA_SORT_COMPARED)});
        }
        if (left < middle || right < end) {
            if (!ta_sort_take(state, driver, !(left < middle))) return false;
            continue;
        }
        /* The run is merged: the next one, or the next width with the arrays swapped. */
        double next = start + 2 * width;
        if (next >= count) {
            ta_binary64 from = locals[TA_SORT_FROM];
            locals[TA_SORT_FROM] = locals[TA_SORT_INTO];
            locals[TA_SORT_INTO] = from;
            locals[TA_SORT_WIDTH].number = width *= 2;
            next = 0;
        }
        locals[TA_SORT_LEFT].number = next;
        locals[TA_SORT_RIGHT].number = next + width < count ? next + width : count;
    }
}

static bool ta_sort_read(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode);
static bool ta_sort_length(ta_tinyscript_executor *state, const ta_visit *sort, const ta_visit_outcome *outcome);
static bool ta_sort_keep(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value);

bool ta_sort_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    unsigned mode = input->step / TA_SORT_PHASES, phase = input->step % TA_SORT_PHASES;
    if (mode == 0 || mode >= TA_SORT_MODES) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 *locals = driver->locals;
    switch (phase) {
        case TA_SORT_COMPARED: {
            /* An object's ToNumber is a request of Number, which answers here again. */
            if (ta_object_type(ta_tag_kind(input->value.bits)))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                    ta_pack_value(TA_VOID, 0), &input->value, 1, ta_sort_step(mode, TA_SORT_COMPARED)});
            bool right;
            if (!ta_sort_answer(state, input->value, &right) || !ta_sort_take(state, driver, right)) return false;
            return ta_sort_merge(state, driver, mode);
        }
        case TA_SORT_KEY: return ta_sort_key(state, driver, mode);
        case TA_SORT_KEYED: return ta_sort_pair(state, driver, input->value) && ta_sort_key(state, driver, mode);
        case TA_SORT_LENGTH_GET: case TA_SORT_LENGTH_GOT: case TA_SORT_LENGTH_NUMBER:
            return ta_sort_length(state, &(ta_visit){driver, mode}, &(ta_visit_outcome){phase, input->value});
        case TA_SORT_ELEMENT: return ta_sort_read(state, driver, mode);
        case TA_SORT_ELEMENT_HAS: {
            bool present;
            if (!ta_iterate_truth(state, input->value, &present)) return false;
            if (!present) {
                locals[TA_SORT_READ_INDEX].number += 1;
                return ta_sort_read(state, driver, mode);
            }
            const ta_binary64 arguments[3] = {locals[TA_SORT_OBJECT], locals[TA_SORT_READ_INDEX], locals[TA_SORT_OBJECT]};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_STATIC_REFLECT_GET),
                ta_pack_value(TA_VOID, 0), arguments, 3, ta_sort_step(mode, TA_SORT_ELEMENT_GOT)});
        }
        case TA_SORT_ELEMENT_GOT: return ta_sort_keep(state, driver, input->value) && ta_sort_read(state, driver, mode);
        case TA_SORT_WRITTEN: case TA_SORT_DELETED: {
            bool done;
            if (!ta_iterate_truth(state, input->value, &done)) return false;
            if (!done) return ta_language_error(state, TA_ERROR_TYPEERROR, phase == TA_SORT_WRITTEN ?
                "Cannot assign to a read-only property" : "Cannot delete a non-configurable property");
            locals[TA_SORT_LEFT].number += 1;
            return ta_sort_write(state, driver);
        }
        default: return ta_sort_merge(state, driver, mode);
    }
}

/* An array of len elements of a list, with nothing in it: the array a merge writes into. */
static bool ta_sort_copy(ta_tinyscript_executor *state, ta_binary64 values, ta_binary64 *copy)
{
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    *copy = ta_pack_value(TA_ARRAY, ta_pop(state));
    uint32_t count = ta_sort_count(state, values);
    for (uint32_t index = 0; index < count; ++index) {
        if (!ta_push_slot(state, *copy) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, index)) ||
            !ta_push_slot(state, ta_sort_at(state, values, index)) || !ta_define_array_result(state)) return false;
        ta_drop(state, 1);
    }
    return true;
}

static bool ta_sort_append(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 value)
{
    if (!ta_push_slot(state, list) || !ta_push_slot(state, ta_pack_value(TA_NUMBER, ta_sort_count(state, list))) ||
        !ta_push_slot(state, value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* The values read: the object becomes [the array written, its length, its undefined values' count]
 * (toSorted's array made here, sort writing its receiver), and the merge starts. */
static bool ta_sort_begin(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals, target = locals[TA_SORT_OBJECT], into;
    if (mode == TA_SORT_ARRAY_COPY) {
        if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
        target = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    const ta_binary64 record[3] = {target, ta_pack_value(TA_NUMBER, locals[TA_SORT_READ_LENGTH].number),
        ta_pack_value(TA_NUMBER, locals[TA_SORT_READ_UNDEFINEDS].number)};
    if (!ta_array_from_arguments(state, (ta_native_arguments){record, 3}, false)) return false;
    locals[TA_SORT_OBJECT] = ta_pop_slot(state);
    if (!ta_sort_copy(state, locals[TA_SORT_FROM], &into)) return false;
    uint32_t count = ta_sort_count(state, locals[TA_SORT_FROM]);
    locals[TA_SORT_INTO] = into;
    locals[TA_SORT_WIDTH].number = 1;
    locals[TA_SORT_LEFT].number = 0;
    locals[TA_SORT_RIGHT].number = count < 1 ? count : 1;
    return ta_sort_merge(state, driver, mode);
}

/* A value read: an undefined one counted (it sorts last, uncompared), any other kept. */
static bool ta_sort_keep(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    ta_binary64 *locals = driver->locals;
    locals[TA_SORT_READ_INDEX].number += 1;
    if (ta_tag_kind(value.bits) == TA_VOID) {
        locals[TA_SORT_READ_UNDEFINEDS].number += 1;
        return true;
    }
    return ta_sort_append(state, locals[TA_SORT_FROM], value);
}

/* SortIndexedProperties' reads of a receiver that is no plain array, from the next index: sort's
 * HasProperty skips an absent index (toSorted reads every index); a getter, and an exotic object's
 * HasProperty and Get (ta_visit_exotic), are requests. */
static bool ta_sort_read(ta_tinyscript_executor *state, ta_frame *driver, unsigned mode)
{
    ta_binary64 *locals = driver->locals, list = locals[TA_SORT_OBJECT];
    bool every = mode == TA_SORT_ARRAY_COPY;
    for (unsigned read = 0;; ++read) {
        double index = locals[TA_SORT_READ_INDEX].number;
        if (index >= locals[TA_SORT_READ_LENGTH].number) return ta_sort_begin(state, driver, mode);
        if (read == TA_VISIT_SKIP) {
            ta_driver_continue(driver, ta_sort_step(mode, TA_SORT_ELEMENT));
            return true;
        }
        if (ta_visit_exotic(state, list)) {
            const ta_binary64 arguments[3] = {list, {.number = index}, list};
            return ta_driver_call(state, driver, &(ta_driver_call_spec){
                ta_pack_value(TA_NATIVE, every ? TA_NATIVE_STATIC_REFLECT_GET : TA_NATIVE_STATIC_REFLECT_HAS), ta_pack_value(TA_VOID, 0),
                arguments, every ? 3 : 2, ta_sort_step(mode, every ? TA_SORT_ELEMENT_GOT : TA_SORT_ELEMENT_HAS)});
        }
        ta_visit_element element = ta_visit_read(state, list, index);
        if (!element.present && !every) {
            locals[TA_SORT_READ_INDEX].number += 1;
            continue;
        }
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        if (element.present && ta_tag_kind(element.raw) == TA_ACCESSOR) {
            ta_accessor_descriptor pair;
            if (!ta_accessor_pair(state, element.raw, &pair)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (ta_callable(pair.get))
                return ta_driver_call(state, driver, &(ta_driver_call_spec){pair.get, list, NULL, 0, ta_sort_step(mode, TA_SORT_ELEMENT_GOT)});
        } else if (element.present) value.bits = element.raw;
        if (!ta_sort_keep(state, driver, value)) return false;
    }
}

/* LengthOfArrayLike(obj) as steps: the Get, an object's ToNumber a request of Number, ToLength;
 * toSorted's ArrayCreate(len) refuses a length past 2^32 - 1 before any element is read. */
static bool ta_sort_length(ta_tinyscript_executor *state, const ta_visit *sort, const ta_visit_outcome *outcome)
{
    ta_frame *driver = sort->driver;
    ta_binary64 *locals = driver->locals, value = outcome->value;
    unsigned mode = sort->mode, phase = outcome->phase;
    if (phase == TA_SORT_LENGTH_GET) {
        ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_SORT_OBJECT], ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
            ta_sort_step(mode, TA_SORT_LENGTH_GOT), &value});
        if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
        phase = TA_SORT_LENGTH_GOT;
    }
    if (phase == TA_SORT_LENGTH_GOT) {
        if (ta_object_type(ta_tag_kind(value.bits)))
            return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_GLOBAL_NUMBER),
                ta_pack_value(TA_VOID, 0), &value, 1, ta_sort_step(mode, TA_SORT_LENGTH_NUMBER)});
        if (!ta_push_slot(state, value) || !ta_value_convert(state, TA_INTRINSIC_VALUE_TO_NUMBER)) return false;
        value = ta_pop_slot(state);
    }
    double n = value.number;
    double length = !(n >= 1) ? 0 : n >= 9007199254740991.0 ? 9007199254740991.0 : (double)(uint64_t)n;
    if (mode == TA_SORT_ARRAY_COPY && length > 4294967295.0) return ta_language_error(state, TA_ERROR_RANGEERROR, "Invalid array length");
    locals[TA_SORT_READ_LENGTH].number = length;
    return ta_sort_read(state, driver, mode);
}

/* Whether an own slot of an array's or a plain record's storage holds an index whose value is an
 * accessor (any value when values is set: an object's ToString may be guest code). */
typedef struct { const ta_own_source *source; bool values; } ta_sort_slots;

static bool ta_sort_slot_guest(ta_sort_slots slots)
{
    for (uint32_t i = 0; i < slots.source->named + slots.source->slots; ++i) {
        ta_map_pair pair = ta_own_slot(slots.source, i);
        if (pair.key.type != TA_NUMBER) continue;
        uint8_t held = ta_tag_kind(pair.value);
        if (held == TA_ACCESSOR || (slots.values && ta_object_type(held))) return true;
    }
    return false;
}

/* Whether sort or toSorted without a comparator meets guest code the array native refuses: a
 * receiver that is an object but no array, or an array with a read-only length, an element that is
 * an accessor or an object (its ToString), or, when it has holes, an index accessor on its chain
 * (a prototype that is no array or plain record counts as one). The scan visits the array's own
 * slots, and its chain's only for an array with holes. */
static bool ta_sort_guest(ta_tinyscript_executor *state, ta_binary64 receiver)
{
    uint8_t kind = ta_tag_kind(receiver.bits);
    if (!ta_object_type(kind)) return false;
    if (kind != TA_ARRAY) return true;
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(receiver));
    if (!array || array->length_read_only || array->has_own_accessors) return true;
    ta_own_source own = {.table = &array->elements, .slots = array->elements.size};
    if (ta_sort_slot_guest((ta_sort_slots){&own, true})) return true;
    bool holes = array->elements.size < array->length;
    for (uint32_t i = 0; !holes && array->elements.dense && i < array->elements.size; ++i)
        holes = ta_tag_kind(array->elements.values[i]) == 0;
    if (!holes) return false;
    for (ta_binary64 owner = ta_parent_ref(state, receiver); ta_tag_kind(owner.bits) != TA_NULL; owner = ta_parent_ref(state, owner)) {
        if (!(uint32_t)owner.bits) continue; /* An intrinsic prototype not made yet holds no index. */
        if (ta_proxy_object(state, owner)) return true;
        ta_own_source source = {0};
        if (ta_tag_kind(owner.bits) == TA_ARRAY) {
            const ta_array *parent = ta_array_at(state, ta_unpack_scalar(owner));
            if (!parent || parent->has_own_accessors) return true;
            continue;
        }
        const ta_record *record = ta_tag_kind(owner.bits) == TA_RECORD ? ta_record_at(state, ta_unpack_scalar(owner)) : NULL;
        if (!record || record->indices != TA_INDICES_NONE) return true;
        ta_record_own_source(record, &source);
        if (ta_sort_slot_guest((ta_sort_slots){&source, false})) return true;
    }
    return false;
}

bool ta_sort_start(ta_tinyscript_executor *state, const ta_sort_request *request, bool *started)
{
    *started = false;
    ta_binary64 receiver = request->receiver, object = receiver;
    bool typed = request->mode == TA_SORT_TYPED || request->mode == TA_SORT_TYPED_COPY;
    /* Without a comparator a proxy, whose reads and writes are its traps, and a receiver whose reads
     * or ToString meet guest code take the driver. */
    bool ordered = ta_tag_kind(request->compare.bits) == TA_VOID && !typed &&
        (ta_proxy_object(state, receiver) || ta_sort_guest(state, receiver));
    if (!ta_callable(request->compare) && !ordered) return true;
    double length = 0;
    if (typed) {
        length = ta_typed_length(state, receiver);
        if (length < 0) return ta_language_error(state, TA_ERROR_TYPEERROR, "this is not a typed array.");
        if (ta_detached_view(state, receiver)) return ta_detached_error(state);
    } else {
        /* A plain array whose elements and holes read no getter is read here; any other receiver is
         * read as steps (ta_sort_length), sort's writes too: a proxy's by Reflect.set and
         * Reflect.deleteProperty requests, its traps, a false answer a TypeError. */
        uint8_t kind = ta_tag_kind(receiver.bits);
        if (kind == TA_NULL || kind == TA_VOID) return ta_language_error(state, TA_ERROR_TYPEERROR, "Array method requires a receiver");
        if (!ta_object_type(kind)) {
            if (!ta_box_object(state, receiver, TA_BOX_TO_OBJECT)) return false;
            receiver = ta_pop_slot(state);
        }
        bool proxy = ta_proxy_object(state, receiver) != NULL;
        const ta_array *array = kind == TA_ARRAY && !proxy ? ta_array_at(state, ta_unpack_scalar(receiver)) : NULL;
        bool plain = array && !array->length_read_only;
        length = plain ? array->length : 0;
        for (double index = 0; plain && index < length; ++index) {
            ta_visit_element element = ta_visit_read(state, receiver, index);
            plain = !(element.present && ta_tag_kind(element.raw) == TA_ACCESSOR);
        }
        if (!plain) {
            state->hot.value_count = request->base;
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            unsigned mode = request->mode == TA_SORT_ARRAY ? TA_SORT_ARRAYLIKE : TA_SORT_ARRAY_COPY;
            ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
            ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
                [TA_SORT_OBJECT - 1] = receiver, [TA_SORT_COMPARE - 1] = request->compare,
                [TA_SORT_FROM - 1] = ta_pack_value(TA_ARRAY, ta_pop(state)), [TA_SORT_INTO - 1] = undefined,
                [TA_SORT_READ_LENGTH - 1] = {.number = 0}, [TA_SORT_READ_INDEX - 1] = {.number = 0}, [TA_SORT_READ_UNDEFINEDS - 1] = {.number = 0},
            };
            if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SORT, .operands = operands,
                    .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
            ta_driver_continue(ta_frame_top(state), ta_sort_step(mode, TA_SORT_LENGTH_GET));
            *started = true;
            return true;
        }
    }
    state->hot.value_count = request->base;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 values = ta_pack_value(TA_ARRAY, ta_pop(state)), into;
    double undefineds = 0;
    for (double index = 0; index < length; ++index) {
        ta_binary64 value = ta_pack_value(TA_VOID, 0);
        if (typed) {
            if (!ta_typed_read(state, &(ta_typed_slot){.array = receiver, .index = index}, &value)) return false;
        } else {
            ta_visit_element element = ta_visit_read(state, receiver, index);
            if (!element.present && request->mode == TA_SORT_ARRAY) continue; /* sort skips holes; toSorted reads them as undefined. */
            if (element.present) value.bits = element.raw;
            if (ta_tag_kind(value.bits) == TA_VOID) {
                undefineds += 1;
                continue;
            }
        }
        if (!ta_sort_append(state, values, value)) return false;
    }
    if (!ta_sort_copy(state, values, &into)) return false;
    if (request->mode == TA_SORT_TYPED_COPY) {
        const ta_byte_box *box = ta_byte_array_at(state, receiver);
        if (!ta_typed_create(state, &(ta_typed_shape){box->type, length})) return false;
        object = ta_pop_slot(state);
    } else if (!typed) {
        ta_binary64 target = receiver;
        if (request->mode == TA_SORT_ARRAY_COPY) {
            if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
            target = ta_pack_value(TA_ARRAY, ta_pop(state));
        }
        const ta_binary64 record[3] = {target, ta_pack_value(TA_NUMBER, length), ta_pack_value(TA_NUMBER, undefineds)};
        if (!ta_array_from_arguments(state, (ta_native_arguments){record, 3}, false)) return false;
        object = ta_pop_slot(state);
    }
    uint32_t count = ta_sort_count(state, values);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_SORT_OBJECT - 1] = object, [TA_SORT_COMPARE - 1] = request->compare, [TA_SORT_FROM - 1] = values,
        [TA_SORT_INTO - 1] = into, [TA_SORT_WIDTH - 1] = {.number = 1}, [TA_SORT_LEFT - 1] = {.number = 0},
        [TA_SORT_RIGHT - 1] = {.number = count < 1 ? count : 1},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_SORT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_sort_step(request->mode, TA_SORT_MERGE));
    *started = true;
    return true;
}

bool ta_visit_slice_start(ta_tinyscript_executor *state, const ta_typed_slice *slice, bool *started)
{
    *started = false;
    ta_typed_range range;
    if (!ta_typed_slice_range(state, &(ta_typedarray_call){TA_NATIVE_PROTO_TYPEDARRAY_SLICE, slice->receiver, slice->args}, &range))
        return false;
    if (ta_typed_default_species(state, slice->receiver)) return true; /* The native copies the bytes. */
    *started = true;
    return ta_visit_slice_run(state, slice, range);
}

bool ta_visit_slice_run(ta_tinyscript_executor *state, const ta_typed_slice *slice, ta_typed_range range)
{
    state->hot.value_count = slice->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = slice->receiver, [TA_VISIT_CALLBACK - 1] = undefined, [TA_VISIT_THIS - 1] = undefined,
        [TA_VISIT_LENGTH - 1] = {.number = range.count}, [TA_VISIT_INDEX - 1] = {.number = range.start},
        [TA_VISIT_RESULT - 1] = undefined, [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = slice->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_SLICE, TA_VISIT_CREATE));
    return true;
}

bool ta_visit_params_start(ta_tinyscript_executor *state, const ta_visit_request *request)
{
    ta_params_pair probe = {.index = UINT32_MAX};
    if (!ta_params_entry(state, request->list, &probe)) return false; /* Its TypeError for another receiver. */
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    state->hot.value_count = request->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->list, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = request->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = undefined,
        [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_PARAMS, TA_VISIT_NEXT));
    return true;
}

bool ta_visit_flatmap_start(ta_tinyscript_executor *state, const ta_visit_request *request, bool *started)
{
    ta_visit_request flat = *request;
    flat.mode = TA_VISIT_FLATMAP;
    return ta_visit_start(state, &flat, started);
}

bool ta_visit_collection_start(ta_tinyscript_executor *state, const ta_collection_visit *request)
{
    ta_binary64 collection = ta_collection_value(state, request->receiver);
    if (ta_tag_kind(collection.bits) != request->owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    ta_ordered_table *table = ta_table_at(state, ta_unpack_scalar(collection), request->owner);
    if (!table) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_table_observe(table, ta_heap_arena(state))) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT); /* Ordinals for the cursor. */
    state->hot.value_count = request->base;
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->receiver, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = request->option,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = collection,
        [TA_VISIT_VALUE - 1] = undefined,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_COLLECTION, TA_VISIT_NEXT));
    return true;
}

bool ta_visit_compute_start(ta_tinyscript_executor *state, const ta_collection_visit *request)
{
    ta_binary64 collection = ta_collection_value(state, request->receiver), key = request->option, value;
    if (ta_tag_kind(collection.bits) != request->owner)
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Incompatible collection method receiver");
    ta_key lookup = {.type = ta_tag_kind(key.bits), .value = ta_unpack_scalar(key)};
    if (request->owner == TA_WEAK_MAP && !ta_can_be_held_weakly(state, &lookup))
        return ta_language_error(state, TA_ERROR_TYPEERROR, "Invalid weak collection key");
    if (!ta_callable(request->callback)) return ta_language_error(state, TA_ERROR_TYPEERROR, "The callback is not a function");
    if (ta_tag_kind(key.bits) == TA_NUMBER && key.number == 0) { /* -0 is +0. */
        key = ta_pack_value(TA_NUMBER, 0);
        lookup.value = 0;
    }
    const ta_ordered_table *map = ta_table_at(state, ta_unpack_scalar(collection), request->owner);
    if (!map || !ta_make_key(state, &lookup)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    bool answered = ta_map_get(map, &lookup, &value.bits); /* Present: its value, no call. */
    const ta_prepared_function *fn = answered ? NULL : ta_visit_fast_function(state, request->callback);
    if (fn && state->native.journal.fuel >= 4) { /* A fast callback runs here (ta_visit_run_fast). */
        ta_cell_undo_log undo = {0};
        uint32_t limit = state->native.journal.fuel - 2 > UINT32_MAX ? UINT32_MAX : (uint32_t)(state->native.journal.fuel - 2);
        ta_fast_call call = {.callee = request->callback, .receiver = ta_pack_value(TA_VOID, 0), .arguments = &key, .count = 1,
            .budget = limit, .undo = &undo};
        answered = ta_visit_run_fast(state, fn, &call);
        if (!answered && (state->hot.status != TA_TINYSCRIPT_YIELD || state->hot.pending_error)) return false;
        if (answered) {
            state->native.journal.fuel -= (uint64_t)call.cost + 2;
            value = call.result;
            if (!ta_compute_store(state, &(ta_map_entry){collection, key, value})) return false;
        }
    }
    state->hot.value_count = request->base;
    if (answered) return ta_push_slot(state, value) && (!request->truth_result || ta_boolean_result(state));
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_VISIT_LIST - 1] = request->receiver, [TA_VISIT_CALLBACK - 1] = request->callback, [TA_VISIT_THIS - 1] = undefined,
        [TA_VISIT_LENGTH - 1] = {.number = 0}, [TA_VISIT_INDEX - 1] = {.number = 0}, [TA_VISIT_RESULT - 1] = collection,
        [TA_VISIT_VALUE - 1] = key,
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_VISIT, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), ta_visit_step(TA_VISIT_COMPUTE, TA_VISIT_NEXT));
    return true;
}

/* JSON.parse's reviver on the JSON driver (TA_DRIVER_JSON): InternalizeJSONProperty (25.5.1.1) as an
 * explicit walk, each reviver call a request. The walk's frames are an internal array of
 * TA_JSON_FIELDS values each: the holder and name the frame revives, the node read from them, its
 * keys (null for an array, whose names are its indices) and how many, and the next of them. A plain
 * record or array is read, listed, defined and deleted in C; a proxy or an exotic object through
 * Array.isArray, Reflect.get, Number, Object.keys, Reflect.deleteProperty and
 * Reflect.defineProperty, each a request. */
enum { TA_JSON_CALLBACK = 1, TA_JSON_FRAMES, TA_JSON_DEPTH };
enum { TA_JSON_HOLDER, TA_JSON_NAME, TA_JSON_NODE, TA_JSON_KEYS, TA_JSON_EXTENT, TA_JSON_POSITION, TA_JSON_SNAP, TA_JSON_FIELDS };
typedef enum { TA_JSON_READ = 1, TA_JSON_GOT, TA_JSON_ISARRAY, TA_JSON_LENGTH, TA_JSON_KEYED, TA_JSON_LOOP, TA_JSON_REVIVED } ta_json_revive_step;
typedef struct { uint32_t frame; unsigned field; ta_binary64 value; } ta_json_slot;
typedef struct { ta_binary64 holder; ta_key key; ta_binary64 value; } ta_json_entry;

static uint32_t ta_json_depth(const ta_frame *driver)
{
    return (uint32_t)driver->locals[TA_JSON_DEPTH].number;
}

static ta_binary64 ta_json_field(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    const ta_array *frames = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_JSON_FRAMES]));
    uint32_t at = (ta_json_depth(driver) - 1) * TA_JSON_FIELDS + field;
    return (ta_binary64){.bits = frames ? ta_array_element(state, frames, at) : ta_tag_prefix(TA_VOID)};
}

/* Sets a field of a frame in the frames array. */
static bool ta_json_set(ta_tinyscript_executor *state, ta_binary64 frames, ta_json_slot slot)
{
    double at = (double)slot.frame * (double)TA_JSON_FIELDS + (double)slot.field;
    if (!ta_push_slot(state, frames) || !ta_push_slot(state, (ta_binary64){.number = at}) ||
        !ta_push_slot(state, slot.value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* Sets a field of the top frame. */
static bool ta_json_top(ta_tinyscript_executor *state, const ta_frame *driver, ta_json_slot slot)
{
    slot.frame = ta_json_depth(driver) - 1;
    return ta_json_set(state, driver->locals[TA_JSON_FRAMES], slot);
}

/* A record, an array or a function whose properties C reads and writes: no proxy, no typed array. */
static bool ta_json_plain(const ta_tinyscript_executor *state, ta_binary64 value)
{
    uint8_t kind = ta_tag_kind(value.bits);
    return !ta_proxy_object(state, value) && (kind == TA_ARRAY || (kind == TA_RECORD && !ta_byte_array_at(state, value)));
}

/* CreateDataProperty without the throw: a refusal (a non-extensible or frozen holder) is ignored. */
static bool ta_json_define(ta_tinyscript_executor *state, const ta_json_entry *entry)
{
    ta_binary64 yes = ta_pack_value(TA_BOOLEAN, 1);
    ta_descriptor_input input = {.fields = 1u << TA_DESC_VALUE | 1u << TA_DESC_WRITABLE | 1u << TA_DESC_ENUMERABLE | 1u << TA_DESC_CONFIGURABLE,
        .values = {[TA_DESC_VALUE] = entry->value, [TA_DESC_WRITABLE] = yes, [TA_DESC_ENUMERABLE] = yes, [TA_DESC_CONFIGURABLE] = yes}};
    if (!ta_apply_descriptor(state, (ta_descriptor_definition){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, entry->holder, entry->key, input}))
        return false;
    ta_drop(state, 1);
    return true;
}

/* A request of a static native, its receiver undefined, whose outcome step takes. */
typedef struct { uint32_t id; const ta_binary64 *arguments; uint32_t count, step; } ta_json_request;

static bool ta_json_native(ta_tinyscript_executor *state, ta_frame *driver, const ta_json_request *request)
{
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, request->id), ta_pack_value(TA_VOID, 0),
        request->arguments, request->count, request->step});
}

/* The top frame's node, just read: listed when it is an object, else revived. */
static bool ta_json_got(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 node)
{
    if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_NODE, node}) ||
        !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_POSITION, {.number = 0}})) return false;
    if (!ta_object_type(ta_tag_kind(node.bits))) {
        ta_driver_continue(driver, TA_JSON_LOOP);
        return true;
    }
    if (ta_proxy_object(state, node)) /* IsArray of a proxy: its target's, or a TypeError once revoked. */
        return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &node, 1, TA_JSON_ISARRAY});
    if (ta_tag_kind(node.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(node));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_EXTENT, {.number = array->length}})) return false;
        ta_driver_continue(driver, TA_JSON_LOOP);
        return true;
    }
    if (!ta_json_plain(state, node))
        return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_STATIC_OBJECT_KEYS, &node, 1, TA_JSON_KEYED});
    if (!ta_push_slot(state, node) || !ta_enumerate(state, TA_INTRINSIC_OBJECT_KEYS)) return false;
    ta_binary64 keys = ta_pack_value(TA_ARRAY, ta_pop(state));
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(keys));
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_KEYS, keys}) ||
        !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_EXTENT, {.number = list->length}})) return false;
    ta_driver_continue(driver, TA_JSON_LOOP);
    return true;
}

static ta_binary64 ta_json_child_snap(ta_tinyscript_executor *state, const ta_frame *driver, ta_binary64 name)
{
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    ta_binary64 snap = ta_json_field(state, driver, TA_JSON_SNAP);
    if (ta_tag_kind(snap.bits) != TA_ARRAY) return undefined;
    const ta_array *pair = ta_array_at(state, ta_unpack_scalar(snap));
    if (!pair || pair->length < 2) return undefined;
    ta_binary64 node = ta_json_field(state, driver, TA_JSON_NODE);
    if (ta_array_element(state, pair, 0) != node.bits) return undefined;
    ta_binary64 children = {.bits = ta_array_element(state, pair, 1)};
    if (ta_tag_kind(children.bits) == TA_ARRAY) {
        if (ta_tag_kind(ta_json_field(state, driver, TA_JSON_KEYS).bits) == TA_ARRAY) return undefined;
        double position = ta_json_field(state, driver, TA_JSON_POSITION).number;
        const ta_array *list = ta_array_at(state, ta_unpack_scalar(children));
        return list && position < list->length ? (ta_binary64){.bits = ta_array_element(state, list, (uint32_t)position)} : undefined;
    }
    if (ta_tag_kind(children.bits) == TA_RECORD) {
        ta_key key;
        uint64_t found;
        const ta_record *record = ta_record_at(state, ta_unpack_scalar(children));
        if (record && ta_property_key(state, name, &key) && ta_record_lookup(state, (ta_record_key){record, &key}, &found))
            return (ta_binary64){.bits = found};
    }
    return undefined;
}

static bool ta_json_context(ta_tinyscript_executor *state, const ta_frame *driver, ta_binary64 *out)
{
    if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 context = ta_pack_value(TA_RECORD, ta_pop(state));
    ta_binary64 snap = ta_json_field(state, driver, TA_JSON_SNAP);
    if (ta_tag_kind(snap.bits) == TA_ARRAY) {
        const ta_array *pair = ta_array_at(state, ta_unpack_scalar(snap));
        if (pair && pair->length >= 2) {
            ta_binary64 orig = {.bits = ta_array_element(state, pair, 0)};
            ta_binary64 payload = {.bits = ta_array_element(state, pair, 1)};
            ta_binary64 node = ta_json_field(state, driver, TA_JSON_NODE);
            if (ta_tag_kind(payload.bits) == TA_STRING) {
                if (!ta_same_value(state, node, orig)) return false;
                if (ta_unpack_scalar(ta_pop_slot(state)) != 0) {
                    ta_key source_key;
                    if (!ta_push_slot(state, context) || !ta_ascii_value(state, ta_text("source")) ||
                        !ta_property_key(state, ta_pop_slot(state), &source_key) ||
                        !ta_json_define(state, &(ta_json_entry){context, source_key, payload})) return false;
                    ta_drop(state, 1);
                }
            }
        }
    }
    *out = context;
    return true;
}

/* The next child of the top frame, or the reviver's call on its node once there is none. */
static bool ta_json_loop(ta_tinyscript_executor *state, ta_frame *driver)
{
    double position = ta_json_field(state, driver, TA_JSON_POSITION).number;
    if (position < ta_json_field(state, driver, TA_JSON_EXTENT).number) {
        ta_binary64 keys = ta_json_field(state, driver, TA_JSON_KEYS), name;
        if (ta_tag_kind(keys.bits) == TA_ARRAY) {
            const ta_array *list = ta_array_at(state, ta_unpack_scalar(keys));
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            name.bits = ta_array_element(state, list, (uint32_t)position);
        } else {
            if (!ta_value_string(state, (ta_binary64){.number = position})) return false;
            name = ta_pack_value(TA_STRING, ta_pop(state));
        }
        ta_binary64 child_snap = ta_json_child_snap(state, driver, name);
        uint32_t child = ta_json_depth(driver);
        ta_binary64 frames = driver->locals[TA_JSON_FRAMES];
        if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_POSITION, {.number = position + 1}}) ||
            !ta_json_set(state, frames, (ta_json_slot){child, TA_JSON_HOLDER, ta_json_field(state, driver, TA_JSON_NODE)}) ||
            !ta_json_set(state, frames, (ta_json_slot){child, TA_JSON_NAME, name}) ||
            !ta_json_set(state, frames, (ta_json_slot){child, TA_JSON_KEYS, ta_pack_value(TA_NULL, 0)}) ||
            !ta_json_set(state, frames, (ta_json_slot){child, TA_JSON_EXTENT, {.number = 0}}) ||
            !ta_json_set(state, frames, (ta_json_slot){child, TA_JSON_SNAP, child_snap})) return false;
        driver->locals[TA_JSON_DEPTH].number = child + 1;
        ta_driver_continue(driver, TA_JSON_READ);
        return true;
    }
    ta_binary64 context;
    if (!ta_json_context(state, driver, &context)) return false;
    const ta_binary64 arguments[3] = {ta_json_field(state, driver, TA_JSON_NAME), ta_json_field(state, driver, TA_JSON_NODE), context};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){driver->locals[TA_JSON_CALLBACK],
        ta_json_field(state, driver, TA_JSON_HOLDER), arguments, 3, TA_JSON_REVIVED});
}

/* The reviver's value for the top frame: the walk's result at the root, else written to its holder
 * (deleted when undefined) as its parent's next step. */
static bool ta_json_revived(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 revived)
{
    ta_binary64 holder = ta_json_field(state, driver, TA_JSON_HOLDER), name = ta_json_field(state, driver, TA_JSON_NAME);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_HOLDER, undefined}) ||
        !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_NODE, undefined}) ||
        !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_KEYS, undefined}) ||
        !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_SNAP, undefined})) return false;
    uint32_t depth = ta_json_depth(driver) - 1;
    driver->locals[TA_JSON_DEPTH].number = depth;
    if (depth == 0) return ta_driver_return(state, driver, revived);
    bool remove = ta_tag_kind(revived.bits) == TA_VOID;
    if (!ta_json_plain(state, holder)) {
        if (remove) {
            const ta_binary64 arguments[2] = {holder, name};
            return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_STATIC_REFLECT_DELETEPROPERTY, arguments, 2, TA_JSON_LOOP});
        }
        if (!ta_new_record(state, ta_object_prototype(state), NULL)) return false;
        ta_binary64 descriptor = ta_pack_value(TA_RECORD, ta_pop(state)), yes = ta_pack_value(TA_BOOLEAN, 1);
        if (!ta_push_slot(state, descriptor)) return false; /* Rooted while it is filled. */
        static const int32_t fields[] = {TA_FIELD_VALUE, TA_FIELD_WRITABLE, TA_FIELD_ENUMERABLE, TA_FIELD_CONFIGURABLE};
        for (size_t i = 0; i < sizeof fields / sizeof fields[0]; ++i)
            if (!ta_json_define(state, &(ta_json_entry){descriptor, ta_fixed_key(fields[i]), i ? yes : revived})) return false;
        ta_drop(state, 1);
        const ta_binary64 arguments[3] = {holder, name, descriptor};
        return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_STATIC_REFLECT_DEFINEPROPERTY, arguments, 3, TA_JSON_LOOP});
    }
    ta_key key;
    if (!ta_property_key(state, name, &key)) return false;
    if (remove) {
        bool deleted;
        if (!ta_delete_own(state, (ta_key_query){holder, &key}, &deleted)) return false;
    } else if (!ta_json_define(state, &(ta_json_entry){holder, key, revived})) return false;
    ta_driver_continue(driver, TA_JSON_LOOP);
    return true;
}

/* A proxy's length, read: LengthOfArrayLike's ToLength, a value that is no number converted by Number. */
static bool ta_json_length(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_NUMBER)
        return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_GLOBAL_NUMBER, &value, 1, TA_JSON_LENGTH});
    double size = value.number > 0 ? value.number : 0;
    if (size > 9007199254740991.0) size = 9007199254740991.0;
    if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_EXTENT, {.number = (double)(uint64_t)size}})) return false;
    ta_driver_continue(driver, TA_JSON_LOOP);
    return true;
}

static bool ta_stringify_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input);

bool ta_json_revive_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    if (input->step > TA_JSON_REVIVED) return ta_stringify_steps(state, driver, input);
    ta_binary64 value = input->value;
    switch ((ta_json_revive_step)input->step) {
        case TA_JSON_READ: {
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){ta_json_field(state, driver, TA_JSON_HOLDER),
                ta_json_field(state, driver, TA_JSON_NAME), TA_JSON_GOT, &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_json_got(state, driver, value);
        }
        case TA_JSON_GOT: return ta_json_got(state, driver, value);
        case TA_JSON_ISARRAY: {
            ta_binary64 node = ta_json_field(state, driver, TA_JSON_NODE);
            if (ta_tag_kind(value.bits) != TA_BOOLEAN || ta_unpack_scalar(value) == 0)
                return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_STATIC_OBJECT_KEYS, &node, 1, TA_JSON_KEYED});
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){node, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                TA_JSON_LENGTH, &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_json_length(state, driver, value);
        }
        case TA_JSON_LENGTH: return ta_json_length(state, driver, value);
        case TA_JSON_KEYED: {
            const ta_array *list = ta_tag_kind(value.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(value)) : NULL;
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            if (!ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_KEYS, value}) ||
                !ta_json_top(state, driver, (ta_json_slot){0, TA_JSON_EXTENT, {.number = list->length}})) return false;
            ta_driver_continue(driver, TA_JSON_LOOP);
            return true;
        }
        case TA_JSON_LOOP: return ta_json_loop(state, driver);
        case TA_JSON_REVIVED: return ta_json_revived(state, driver, value);
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

bool ta_json_revive_start(ta_tinyscript_executor *state, const ta_json_revive *request)
{
    state->hot.value_count = request->base;
    ta_binary64 snapshot = ta_pack_value(TA_VOID, 0);
    if (!ta_push_slot(state, request->text) || !ta_push_slot(state, ta_pack_value(TA_VOID, 0)) ||
        !ta_parse_json_source(state, &snapshot)) return false;
    /* The root holder { "": unfiltered } and the frames array, each on the stack until the frames or the driver hold it. */
    if (!ta_push_slot(state, snapshot) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 holder = ta_pack_value(TA_RECORD, ta_pop(state)), empty = ta_pack_value(TA_STRING, (double)INT32_MIN);
    ta_key key;
    if (!ta_push_slot(state, holder) || !ta_property_key(state, empty, &key) ||
        !ta_json_define(state, &(ta_json_entry){holder, key, state->hot.values[state->hot.value_count - 3]})) return false;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 frames = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, frames) ||
        !ta_json_set(state, frames, (ta_json_slot){0, TA_JSON_HOLDER, holder}) ||
        !ta_json_set(state, frames, (ta_json_slot){0, TA_JSON_NAME, empty}) ||
        !ta_json_set(state, frames, (ta_json_slot){0, TA_JSON_KEYS, ta_pack_value(TA_NULL, 0)}) ||
        !ta_json_set(state, frames, (ta_json_slot){0, TA_JSON_EXTENT, {.number = 0}}) ||
        !ta_json_set(state, frames, (ta_json_slot){0, TA_JSON_SNAP, snapshot})) return false;
    state->hot.value_count = request->base;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_JSON_CALLBACK - 1] = request->reviver, [TA_JSON_FRAMES - 1] = frames, [TA_JSON_DEPTH - 1] = {.number = 1},
    };
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JSON, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_JSON_READ);
    return true;
}

/* JSON.stringify with a replacer function, a toJSON or an accessor on the JSON driver (TA_DRIVER_JSON,
 * the stringify steps): SerializeJSONProperty as an explicit walk, each Get, toJSON, replacer and
 * conversion that can be guest code a request. A frame per open object or array holds the node, its
 * keys (null for an array), how many and the next, the texts of its members so far and the key it
 * was reached by; the next unused frame's node is the value in flight. A child that needs no guest
 * code is serialized whole by the native serializer, its newlines indented to its depth. */
enum { TA_STRINGIFY_REPLACER = 1, TA_STRINGIFY_LIST, TA_STRINGIFY_GAP, TA_STRINGIFY_FRAMES, TA_STRINGIFY_DEPTH,
       TA_STRINGIFY_HOLDER, TA_STRINGIFY_KEY };
enum { TA_STRINGIFY_NODE, TA_STRINGIFY_KEYS, TA_STRINGIFY_EXTENT, TA_STRINGIFY_POSITION, TA_STRINGIFY_PARTS, TA_STRINGIFY_REACHED,
       TA_STRINGIFY_FIELDS };
/* The stringify steps follow the reviver's in the same kind. */
typedef enum {
    TA_STRINGIFY_GET = TA_JSON_REVIVED + 1, TA_STRINGIFY_GOT, TA_STRINGIFY_TOJSON, TA_STRINGIFY_REPLACE, TA_STRINGIFY_UNBOX,
    TA_STRINGIFY_SERIALIZE, TA_STRINGIFY_ISARRAY, TA_STRINGIFY_LENGTH, TA_STRINGIFY_KEYED, TA_STRINGIFY_LOOP,
    /* The preparation: the replacer (IsArray of a proxy, the length, each element read, held, and
     * converted), then the space converted. */
    TA_STRINGIFY_PREPARE, TA_STRINGIFY_LIST_ISARRAY, TA_STRINGIFY_LIST_LENGTH, TA_STRINGIFY_LIST_GOT, TA_STRINGIFY_LIST_HELD,
    TA_STRINGIFY_LIST_ITEM, TA_STRINGIFY_SPACE_GOT
} ta_stringify_step;
typedef enum { TA_COMPOSE_MEMBER, TA_COMPOSE_ARRAY, TA_COMPOSE_OBJECT, TA_COMPOSE_INDENT, TA_COMPOSE_LITERAL, TA_COMPOSE_PREFIX } ta_compose_kind;
/* A text made of others: a member (a: the quoted key, b: the value's text), an array's or an object's
 * text (a: its members' texts) closed at depth, a text (a) whose newlines are indented to depth, an
 * ASCII literal, or a text's (a) first depth units. */
typedef struct { ta_compose_kind kind; ta_binary64 a, b, gap; uint32_t depth; ta_bytes literal; } ta_json_compose;

static uint32_t ta_stringify_depth(const ta_frame *driver)
{
    return (uint32_t)driver->locals[TA_STRINGIFY_DEPTH].number;
}

/* A field of frame at: frame 0 holds the key "toJSON" (its node), frames 1 to depth the open
 * objects, and frame depth + 1's node the value in flight. */
typedef struct { uint32_t frame; unsigned field; } ta_stringify_at;

static ta_binary64 ta_stringify_field(ta_tinyscript_executor *state, const ta_frame *driver, ta_stringify_at at)
{
    const ta_array *frames = ta_array_at(state, ta_unpack_scalar(driver->locals[TA_STRINGIFY_FRAMES]));
    return (ta_binary64){.bits = frames ? ta_array_element(state, frames, at.frame * TA_STRINGIFY_FIELDS + at.field) : ta_tag_prefix(TA_VOID)};
}

static ta_binary64 ta_stringify_top(ta_tinyscript_executor *state, const ta_frame *driver, unsigned field)
{
    return ta_stringify_field(state, driver, (ta_stringify_at){ta_stringify_depth(driver), field});
}

static bool ta_stringify_set(ta_tinyscript_executor *state, const ta_frame *driver, ta_json_slot slot)
{
    double at = (double)slot.frame * (double)TA_STRINGIFY_FIELDS + (double)slot.field;
    if (!ta_push_slot(state, driver->locals[TA_STRINGIFY_FRAMES]) || !ta_push_slot(state, (ta_binary64){.number = at}) ||
        !ta_push_slot(state, slot.value) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* The value in flight: kept in the next unused frame's node. */
static bool ta_stringify_keep(ta_tinyscript_executor *state, const ta_frame *driver, ta_binary64 item)
{
    return ta_stringify_set(state, driver, (ta_json_slot){ta_stringify_depth(driver) + 1, TA_STRINGIFY_NODE, item});
}

static ta_binary64 ta_stringify_item(ta_tinyscript_executor *state, const ta_frame *driver)
{
    return ta_stringify_field(state, driver, (ta_stringify_at){ta_stringify_depth(driver) + 1, TA_STRINGIFY_NODE});
}

static void ta_stringify_text(ta_tinyscript_executor *state, ta_writer *out, ta_binary64 text)
{
    ta_string_view view;
    if (ta_string_view_at(state, ta_unpack_scalar(text), &view)) ta_write(out, view.units);
    else out->failed = true;
}

static void ta_stringify_indent(ta_tinyscript_executor *state, ta_writer *out, const ta_json_compose *compose)
{
    ta_write(out, (ta_bytes){(const uint8_t *)"\n\0", 2});
    for (uint32_t i = 0; i < compose->depth; ++i) ta_stringify_text(state, out, compose->gap);
}

static void ta_stringify_write(ta_tinyscript_executor *state, ta_writer *out, const ta_json_compose *compose)
{
    bool gap = ta_unpack_scalar(compose->gap) != (double)INT32_MIN;
    if (compose->kind == TA_COMPOSE_MEMBER) {
        ta_stringify_text(state, out, compose->a);
        ta_write_ascii_units(out, ta_text(gap ? ": " : ":"));
        ta_stringify_text(state, out, compose->b);
        return;
    }
    if (compose->kind == TA_COMPOSE_LITERAL) {
        ta_write_ascii_units(out, compose->literal);
        return;
    }
    if (compose->kind == TA_COMPOSE_PREFIX) {
        ta_string_view view;
        if (!ta_string_view_at(state, ta_unpack_scalar(compose->a), &view)) out->failed = true;
        else ta_write(out, (ta_bytes){view.units.data, view.units.length < 2u * compose->depth ? view.units.length : 2u * compose->depth});
        return;
    }
    if (compose->kind == TA_COMPOSE_INDENT) {
        ta_string_view view;
        if (!ta_string_view_at(state, ta_unpack_scalar(compose->a), &view)) {
            out->failed = true;
            return;
        }
        size_t copied = 0;
        for (size_t at = 0; at < view.units.length; at += 2) {
            if (view.units.data[at] != '\n' || view.units.data[at + 1] != 0) continue;
            ta_write(out, (ta_bytes){view.units.data + copied, at - copied});
            ta_stringify_indent(state, out, compose);
            copied = at + 2;
        }
        ta_write(out, (ta_bytes){view.units.data + copied, view.units.length - copied});
        return;
    }
    bool array = compose->kind == TA_COMPOSE_ARRAY;
    const ta_array *parts = ta_array_at(state, ta_unpack_scalar(compose->a));
    uint32_t count = parts ? parts->length : 0;
    ta_write_ascii_units(out, ta_text(array ? "[" : "{"));
    ta_json_compose inner = *compose, outer = *compose;
    outer.depth = compose->depth - 1;
    for (uint32_t i = 0; i < count; ++i) {
        if (i) ta_write_ascii_units(out, ta_text(","));
        if (gap) ta_stringify_indent(state, out, &inner);
        ta_stringify_text(state, out, (ta_binary64){.bits = ta_array_element(state, parts, i)});
    }
    if (count && gap) ta_stringify_indent(state, out, &outer);
    ta_write_ascii_units(out, ta_text(array ? "]" : "}"));
}

/* Pushes the composed text, a string. */
static bool ta_stringify_compose(ta_tinyscript_executor *state, const ta_json_compose *compose)
{
    ta_arena *arena = ta_heap_arena(state);
    size_t before = arena->used;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    size_t room = arena->capacity - arena->used;
    *storage = (ta_buffer){arena->data + arena->used, room, 0};
    for (;;) {
        ta_writer out = {storage, false};
        ta_stringify_write(state, &out, compose);
        if (!out.failed) break;
        *storage = (ta_buffer){storage->data, room, 0};
        if (!ta_heap_room_grow(arena, storage)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        room = storage->capacity;
        storage->length = 0;
    }
    if (!ta_finish_string(state, storage, before)) return false;
    return ta_push_slot(state, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The native serializer's text for value with the list and the gap: null of payload 1 when it needs guest code. */
static bool ta_stringify_native(ta_tinyscript_executor *state, const ta_frame *driver, ta_binary64 value)
{
    ta_binary64 list = driver->locals[TA_STRINGIFY_LIST], gap = driver->locals[TA_STRINGIFY_GAP];
    return ta_push_slot(state, value) && ta_push_slot(state, list) && ta_push_slot(state, gap) && ta_stringify_json(state);
}

static bool ta_stringify_request(ta_tinyscript_executor *state, ta_frame *driver, const ta_json_request *request)
{
    return ta_json_native(state, driver, request);
}

static bool ta_stringify_done(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 text);

/* An object to serialize: whole by the native serializer when it needs no guest code, else a frame. */
static bool ta_stringify_open(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 node)
{
    uint32_t depth = ta_stringify_depth(driver);
    if (!ta_callable(driver->locals[TA_STRINGIFY_REPLACER])) {
        if (!ta_stringify_native(state, driver, node)) return false;
        ta_binary64 text = ta_pop_slot(state);
        if (text.bits != ta_pack_value(TA_NULL, 1).bits) {
            if (depth && ta_unpack_scalar(driver->locals[TA_STRINGIFY_GAP]) != (double)INT32_MIN) {
                if (!ta_push_slot(state, text) || !ta_stringify_compose(state, &(ta_json_compose){TA_COMPOSE_INDENT, text, {0},
                        driver->locals[TA_STRINGIFY_GAP], depth, {0}})) return false;
                text = ta_pop_slot(state);
                ta_drop(state, 1);
            }
            return ta_stringify_done(state, driver, text);
        }
    }
    for (uint32_t i = 1; i <= depth; ++i)
        if (ta_stringify_field(state, driver, (ta_stringify_at){i, TA_STRINGIFY_NODE}).bits == node.bits)
            return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a circular structure");
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 parts = ta_pack_value(TA_ARRAY, ta_pop(state));
    ++depth; /* The node, in flight at this frame, opens it. */
    if (!ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_PARTS, parts}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_NODE, node}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_KEYS, ta_pack_value(TA_NULL, 0)}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_EXTENT, {.number = 0}}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_POSITION, {.number = 0}}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_REACHED, driver->locals[TA_STRINGIFY_KEY]})) return false;
    driver->locals[TA_STRINGIFY_DEPTH].number = depth;
    if (ta_proxy_object(state, node))
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &node, 1, TA_STRINGIFY_ISARRAY});
    if (ta_tag_kind(node.bits) == TA_ARRAY) {
        const ta_array *array = ta_array_at(state, ta_unpack_scalar(node));
        if (!array) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        if (!ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_EXTENT, {.number = array->length}})) return false;
        ta_driver_continue(driver, TA_STRINGIFY_LOOP);
        return true;
    }
    ta_binary64 list = driver->locals[TA_STRINGIFY_LIST];
    if (ta_tag_kind(list.bits) != TA_ARRAY && !ta_json_plain(state, node))
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_STATIC_OBJECT_KEYS, &node, 1, TA_STRINGIFY_KEYED});
    if (ta_tag_kind(list.bits) != TA_ARRAY) {
        if (!ta_push_slot(state, node) || !ta_enumerate(state, TA_INTRINSIC_OBJECT_KEYS)) return false;
        list = ta_pack_value(TA_ARRAY, ta_pop(state));
    }
    const ta_array *keys = ta_array_at(state, ta_unpack_scalar(list));
    if (!keys) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_KEYS, list}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_EXTENT, {.number = keys->length}})) return false;
    ta_driver_continue(driver, TA_STRINGIFY_LOOP);
    return true;
}

/* SerializeJSONProperty's last steps, the value converted: a primitive's text, or an object opened. */
static bool ta_stringify_serialize(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 item)
{
    uint8_t kind = ta_tag_kind(item.bits);
    if (ta_object_type(kind) && !ta_callable(item)) {
        if (!ta_json_raw(state, TA_NATIVE_STATIC_JSON_ISRAWJSON, item)) return false;
        if (ta_unpack_scalar(ta_pop_slot(state)) == 0) return ta_stringify_open(state, driver, item);
    }
    if (kind == TA_BIGINT) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot serialize a BigInt to JSON");
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_push_slot(state, item) || !ta_push_slot(state, undefined) || !ta_push_slot(state, undefined) || !ta_stringify_json(state))
        return false;
    return ta_stringify_done(state, driver, ta_pop_slot(state));
}

/* A child's text (undefined when it is omitted) for the top frame, or the result at the root. */
static bool ta_stringify_done(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 text)
{
    uint32_t depth = ta_stringify_depth(driver);
    if (!depth) return ta_driver_return(state, driver, text);
    bool array = ta_tag_kind(ta_stringify_top(state, driver, TA_STRINGIFY_KEYS).bits) != TA_ARRAY;
    if (!array && ta_tag_kind(text.bits) == TA_VOID) {
        ta_driver_continue(driver, TA_STRINGIFY_LOOP);
        return true;
    }
    if (array && ta_tag_kind(text.bits) == TA_VOID) {
        if (!ta_stringify_compose(state, &(ta_json_compose){.kind = TA_COMPOSE_LITERAL, .literal = ta_text("null")})) return false;
        text = ta_pop_slot(state);
    }
    if (!array) {
        ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
        if (!ta_push_slot(state, text) || !ta_push_slot(state, driver->locals[TA_STRINGIFY_KEY]) || !ta_push_slot(state, undefined) ||
            !ta_push_slot(state, undefined) || !ta_stringify_json(state)) return false;
        ta_binary64 quoted = state->hot.values[state->hot.value_count - 1];
        if (!ta_stringify_compose(state, &(ta_json_compose){TA_COMPOSE_MEMBER, quoted, text, driver->locals[TA_STRINGIFY_GAP], 0, {0}}))
            return false;
        text = ta_pop_slot(state);
        ta_drop(state, 2);
    }
    ta_binary64 parts = ta_stringify_top(state, driver, TA_STRINGIFY_PARTS);
    const ta_array *list = ta_array_at(state, ta_unpack_scalar(parts));
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    if (!ta_push_slot(state, parts) || !ta_push_slot(state, (ta_binary64){.number = list->length}) || !ta_push_slot(state, text) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    ta_driver_continue(driver, TA_STRINGIFY_LOOP);
    return true;
}

/* The top frame's next member, or its text once there is none. */
static bool ta_stringify_loop(ta_tinyscript_executor *state, ta_frame *driver)
{
    uint32_t depth = ta_stringify_depth(driver);
    double position = ta_stringify_top(state, driver, TA_STRINGIFY_POSITION).number;
    ta_binary64 keys = ta_stringify_top(state, driver, TA_STRINGIFY_KEYS);
    if (position < ta_stringify_top(state, driver, TA_STRINGIFY_EXTENT).number) {
        ta_binary64 key;
        if (ta_tag_kind(keys.bits) == TA_ARRAY) {
            const ta_array *list = ta_array_at(state, ta_unpack_scalar(keys));
            if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
            key.bits = ta_array_element(state, list, (uint32_t)position);
        } else {
            if (!ta_value_string(state, (ta_binary64){.number = position})) return false;
            key = ta_pack_value(TA_STRING, ta_pop(state));
        }
        if (!ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_POSITION, {.number = position + 1}})) return false;
        driver->locals[TA_STRINGIFY_HOLDER] = ta_stringify_top(state, driver, TA_STRINGIFY_NODE);
        driver->locals[TA_STRINGIFY_KEY] = key;
        ta_driver_continue(driver, TA_STRINGIFY_GET);
        return true;
    }
    ta_compose_kind kind = ta_tag_kind(keys.bits) == TA_ARRAY ? TA_COMPOSE_OBJECT : TA_COMPOSE_ARRAY;
    if (!ta_stringify_compose(state, &(ta_json_compose){kind, ta_stringify_top(state, driver, TA_STRINGIFY_PARTS), {0},
            driver->locals[TA_STRINGIFY_GAP], depth, {0}})) return false;
    ta_binary64 text = ta_pop_slot(state);
    if (!ta_push_slot(state, text)) return false;
    driver->locals[TA_STRINGIFY_KEY] = ta_stringify_top(state, driver, TA_STRINGIFY_REACHED);
    ta_binary64 undefined = ta_pack_value(TA_VOID, 0);
    if (!ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_NODE, undefined}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_PARTS, undefined}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){depth, TA_STRINGIFY_KEYS, undefined})) return false;
    driver->locals[TA_STRINGIFY_DEPTH].number = depth - 1;
    ta_drop(state, 1);
    return ta_stringify_done(state, driver, text);
}

/* The value after toJSON and the replacer: a Number, String, Boolean or BigInt object unwrapped. */
static bool ta_stringify_unbox(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 item)
{
    const ta_binary64 *boxed = ta_object_type(ta_tag_kind(item.bits)) ? ta_boxed_primitive(state, item) : NULL;
    uint8_t kind = boxed ? ta_tag_kind(boxed->bits) : TA_VOID;
    if (kind == TA_NUMBER || kind == TA_STRING) { /* ToNumber or ToString: its own valueOf or toString may be guest code. */
        if (!ta_stringify_keep(state, driver, item)) return false;
        return ta_stringify_request(state, driver, &(ta_json_request){kind == TA_NUMBER ? TA_NATIVE_GLOBAL_NUMBER : TA_NATIVE_GLOBAL_STRING,
            &item, 1, TA_STRINGIFY_SERIALIZE});
    }
    return ta_stringify_serialize(state, driver, kind == TA_BOOLEAN || kind == TA_BIGINT ? *boxed : item);
}

/* The value after toJSON: the replacer's call with the holder as this, if there is one. */
static bool ta_stringify_replace(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 item)
{
    ta_binary64 replacer = driver->locals[TA_STRINGIFY_REPLACER];
    if (!ta_callable(replacer)) return ta_stringify_unbox(state, driver, item);
    if (!ta_stringify_keep(state, driver, item)) return false;
    const ta_binary64 arguments[2] = {driver->locals[TA_STRINGIFY_KEY], item};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){replacer, driver->locals[TA_STRINGIFY_HOLDER], arguments, 2, TA_STRINGIFY_UNBOX});
}

/* The value read: its toJSON read when it is an object or a BigInt. */
static bool ta_stringify_got(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 item)
{
    uint8_t kind = ta_tag_kind(item.bits);
    if (!ta_object_type(kind) && kind != TA_BIGINT) return ta_stringify_replace(state, driver, item);
    if (!ta_stringify_keep(state, driver, item)) return false;
    ta_binary64 key = ta_stringify_field(state, driver, (ta_stringify_at){0, TA_STRINGIFY_NODE}), method = ta_pack_value(TA_VOID, 0);
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){item, key, TA_STRINGIFY_TOJSON, &method});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    if (!ta_callable(method)) return ta_stringify_replace(state, driver, item);
    return ta_driver_call(state, driver, &(ta_driver_call_spec){method, item, &driver->locals[TA_STRINGIFY_KEY], 1, TA_STRINGIFY_REPLACE});
}

static bool ta_stringify_length(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_NUMBER)
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_GLOBAL_NUMBER, &value, 1, TA_STRINGIFY_LENGTH});
    double size = value.number > 0 ? value.number : 0;
    if (size > 9007199254740991.0) size = 9007199254740991.0;
    if (!ta_stringify_set(state, driver, (ta_json_slot){ta_stringify_depth(driver), TA_STRINGIFY_EXTENT, {.number = (double)(uint64_t)size}}))
        return false;
    ta_driver_continue(driver, TA_STRINGIFY_LOOP);
    return true;
}

/* The preparation's operands, before the serialization's take their slots: the replacer, the
 * property list being made, the space, the value, the next element's index and the replacer's
 * length. */
enum { TA_PREPARE_SPACE = TA_STRINGIFY_GAP, TA_PREPARE_VALUE = TA_STRINGIFY_FRAMES, TA_PREPARE_INDEX = TA_STRINGIFY_DEPTH,
       TA_PREPARE_LENGTH = TA_STRINGIFY_HOLDER };

/* An item added to the property list unless the list has it already. */
static bool ta_stringify_list_add(ta_tinyscript_executor *state, ta_binary64 list, ta_binary64 item)
{
    ta_string_view text, other;
    const ta_array *made = ta_array_at(state, ta_unpack_scalar(list));
    if (!made || !ta_string_view_at(state, ta_unpack_scalar(item), &text)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (uint32_t i = 0; i < made->length; ++i)
        if (ta_string_view_at(state, ta_unpack_scalar((ta_binary64){.bits = ta_array_element(state, made, i)}), &other) &&
            ta_equal(text.units, other.units)) return true;
    if (!ta_push_slot(state, list) || !ta_push_slot(state, (ta_binary64){.number = made->length}) || !ta_push_slot(state, item) ||
        !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    return true;
}

/* The property list of a plain array of strings and numbers, made in C; false in *plain, and no
 * list, for any other array (an object among its elements, an accessor). */
static bool ta_stringify_list(ta_tinyscript_executor *state, ta_binary64 replacer, bool *plain)
{
    const ta_array *source = ta_array_at(state, ta_unpack_scalar(replacer));
    *plain = false;
    if (!source) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    for (double at = 0; at < source->length; ++at) {
        ta_visit_element element = ta_visit_read(state, replacer, at);
        uint8_t kind = element.present ? ta_tag_kind(element.raw) : TA_VOID;
        if (ta_object_type(kind) || kind == TA_ACCESSOR) return true;
    }
    *plain = true;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 list = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, list)) return false;
    for (double at = 0; at < source->length; ++at) {
        ta_visit_element element = ta_visit_read(state, replacer, at);
        ta_binary64 entry = {.bits = element.present ? element.raw : ta_tag_prefix(TA_VOID)};
        uint8_t kind = ta_tag_kind(entry.bits);
        if (kind != TA_STRING && kind != TA_NUMBER) continue;
        if (!ta_value_string(state, entry)) return false;
        if (!ta_stringify_list_add(state, list, ta_pack_value(TA_STRING, ta_pop(state)))) return false;
    }
    return true;
}

/* The gap from the space, the root holder { "": value } and frame 0 with the key "toJSON": the
 * serialization's operands, then its first Get. */
static bool ta_stringify_begin(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, space = locals[TA_PREPARE_SPACE], value = locals[TA_PREPARE_VALUE];
    uint8_t space_kind = ta_tag_kind(space.bits);
    uint32_t mark = state->hot.value_count; /* What is pushed below stays reachable until the operands hold it. */
    /* The gap: up to ten spaces or the first ten units of a string; the empty string for none. */
    ta_json_compose gap = {.kind = TA_COMPOSE_LITERAL, .literal = ta_text("")};
    ta_binary64 text = ta_pack_value(TA_STRING, (double)INT32_MIN);
    if (space_kind == TA_NUMBER) {
        double width = space.number >= 10 ? 10 : space.number >= 1 ? (double)(uint32_t)space.number : 0;
        gap.literal = (ta_bytes){(const uint8_t *)"          ", (size_t)width};
    }
    if (gap.literal.length && !ta_stringify_compose(state, &gap)) return false;
    if (gap.literal.length) text = ta_pop_slot(state);
    if (space_kind == TA_STRING) {
        ta_string_view view;
        if (!ta_string_view_at(state, ta_unpack_scalar(space), &view)) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
        text = space;
        if (view.units.length > 20) {
            if (!ta_stringify_compose(state, &(ta_json_compose){.kind = TA_COMPOSE_PREFIX, .a = space, .depth = 10})) return false;
            text = ta_pop_slot(state);
        }
    }
    if (!ta_push_slot(state, text) || !ta_new_record(state, ta_object_prototype(state), NULL)) return false;
    ta_binary64 holder = ta_pack_value(TA_RECORD, ta_pop(state)), empty = ta_pack_value(TA_STRING, (double)INT32_MIN);
    ta_key key;
    if (!ta_push_slot(state, holder) || !ta_property_key(state, empty, &key) ||
        !ta_json_define(state, &(ta_json_entry){holder, key, value})) return false;
    if (!ta_stringify_compose(state, &(ta_json_compose){.kind = TA_COMPOSE_LITERAL, .literal = ta_text("toJSON")})) return false;
    ta_binary64 hook = ta_pop_slot(state);
    if (!ta_push_slot(state, hook) || !ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 frames = ta_pack_value(TA_ARRAY, ta_pop(state));
    if (!ta_push_slot(state, frames) || !ta_push_slot(state, frames) || !ta_push_slot(state, (ta_binary64){.number = TA_STRINGIFY_NODE}) ||
        !ta_push_slot(state, hook) || !ta_define_array_result(state)) return false;
    state->hot.value_count = mark;
    if (!ta_callable(locals[TA_STRINGIFY_REPLACER])) locals[TA_STRINGIFY_REPLACER] = ta_pack_value(TA_VOID, 0);
    locals[TA_STRINGIFY_GAP] = text;
    locals[TA_STRINGIFY_FRAMES] = frames;
    locals[TA_STRINGIFY_DEPTH] = (ta_binary64){.number = 0};
    locals[TA_STRINGIFY_HOLDER] = holder;
    locals[TA_STRINGIFY_KEY] = empty;
    ta_driver_continue(driver, TA_STRINGIFY_GET);
    return true;
}

/* The space: a Number object by ToNumber, a String object by ToString, each a request (its valueOf
 * or toString may be guest code). */
static bool ta_stringify_space(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 space = driver->locals[TA_PREPARE_SPACE];
    const ta_binary64 *boxed = ta_object_type(ta_tag_kind(space.bits)) ? ta_boxed_primitive(state, space) : NULL;
    uint8_t kind = boxed ? ta_tag_kind(boxed->bits) : TA_VOID;
    if (kind == TA_NUMBER || kind == TA_STRING)
        return ta_stringify_request(state, driver, &(ta_json_request){kind == TA_NUMBER ? TA_NATIVE_GLOBAL_NUMBER : TA_NATIVE_GLOBAL_STRING,
            &space, 1, TA_STRINGIFY_SPACE_GOT});
    return ta_stringify_begin(state, driver);
}

/* The replacer array's next element, read by Get (a getter or a proxy's trap a request); past its
 * length, the space. */
static bool ta_stringify_list_next(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 *locals = driver->locals, value;
    if (locals[TA_PREPARE_INDEX].number >= locals[TA_PREPARE_LENGTH].number) return ta_stringify_space(state, driver);
    if (!ta_value_string(state, locals[TA_PREPARE_INDEX])) return false;
    ta_binary64 key = ta_pack_value(TA_STRING, ta_pop(state));
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){locals[TA_STRINGIFY_REPLACER], key, TA_STRINGIFY_LIST_GOT, &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    /* Held for the next step rather than handled here, so a long array is a loop, not a recursion. */
    locals[TA_STRINGIFY_KEY] = value;
    ta_driver_continue(driver, TA_STRINGIFY_LIST_HELD);
    return true;
}

/* An element read: a string listed, a number, a Number object or a String object by ToString (an
 * object's a request), anything else skipped. */
static bool ta_stringify_list_item(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 item)
{
    ta_binary64 *locals = driver->locals;
    uint8_t kind = ta_tag_kind(item.bits);
    const ta_binary64 *boxed = ta_object_type(kind) ? ta_boxed_primitive(state, item) : NULL;
    uint8_t boxed_kind = boxed ? ta_tag_kind(boxed->bits) : TA_VOID;
    if (boxed_kind == TA_NUMBER || boxed_kind == TA_STRING)
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_GLOBAL_STRING, &item, 1, TA_STRINGIFY_LIST_ITEM});
    if (kind == TA_NUMBER) {
        if (!ta_value_string(state, item)) return false;
        item = ta_pack_value(TA_STRING, ta_pop(state));
    } else if (kind != TA_STRING) item = ta_pack_value(TA_VOID, 0);
    if (ta_tag_kind(item.bits) == TA_STRING && !ta_stringify_list_add(state, locals[TA_STRINGIFY_LIST], item)) return false;
    locals[TA_PREPARE_INDEX].number += 1;
    return ta_stringify_list_next(state, driver);
}

/* The replacer array's property list, element by element: its length by LengthOfArrayLike (ToLength
 * of an object a request of Number). */
static bool ta_stringify_list_length(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 value)
{
    if (ta_tag_kind(value.bits) != TA_NUMBER)
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_GLOBAL_NUMBER, &value, 1, TA_STRINGIFY_LIST_LENGTH});
    double size = value.number > 0 ? value.number : 0;
    if (size > 9007199254740991.0) size = 9007199254740991.0;
    driver->locals[TA_PREPARE_LENGTH].number = (double)(uint64_t)size;
    driver->locals[TA_PREPARE_INDEX].number = 0;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    driver->locals[TA_STRINGIFY_LIST] = ta_pack_value(TA_ARRAY, ta_pop(state));
    return ta_stringify_list_next(state, driver);
}

/* IsArray(replacer) answered: an array's length read, by Get. */
static bool ta_stringify_list_isarray(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 answer)
{
    if (ta_tag_kind(answer.bits) != TA_BOOLEAN || ta_unpack_scalar(answer) == 0) return ta_stringify_space(state, driver);
    ta_binary64 value;
    ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_STRINGIFY_REPLACER],
        ta_pack_value(TA_STRING, TA_FIELD_LENGTH), TA_STRINGIFY_LIST_LENGTH, &value});
    if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
    return ta_stringify_list_length(state, driver, value);
}

/* The replacer: a function kept; a plain array of strings and numbers listed in C; any other array,
 * a proxy's IsArray among them (a request, a TypeError once revoked), listed element by element. */
static bool ta_stringify_prepare(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_binary64 replacer = driver->locals[TA_STRINGIFY_REPLACER];
    if (ta_callable(replacer) || !ta_object_type(ta_tag_kind(replacer.bits))) return ta_stringify_space(state, driver);
    if (ta_proxy_object(state, replacer))
        return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_STATIC_ARRAY_ISARRAY, &replacer, 1, TA_STRINGIFY_LIST_ISARRAY});
    if (ta_tag_kind(replacer.bits) != TA_ARRAY) return ta_stringify_space(state, driver);
    uint32_t mark = state->hot.value_count;
    bool plain;
    if (!ta_stringify_list(state, replacer, &plain)) return false;
    if (!plain) return ta_stringify_list_isarray(state, driver, ta_pack_value(TA_BOOLEAN, 1));
    driver->locals[TA_STRINGIFY_LIST] = state->hot.values[mark];
    state->hot.value_count = mark;
    return ta_stringify_space(state, driver);
}

bool ta_json_stringify_start(ta_tinyscript_executor *state, const ta_json_stringify *request)
{
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_STRINGIFY_REPLACER - 1] = request->replacer, [TA_STRINGIFY_LIST - 1] = ta_pack_value(TA_VOID, 0),
        [TA_PREPARE_SPACE - 1] = request->space, [TA_PREPARE_VALUE - 1] = request->value,
        [TA_PREPARE_INDEX - 1] = {.number = 0}, [TA_PREPARE_LENGTH - 1] = {.number = 0}, [TA_STRINGIFY_KEY - 1] = ta_pack_value(TA_VOID, 0),
    };
    state->hot.value_count = request->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_JSON, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_STRINGIFY_PREPARE);
    return true;
}
static bool ta_stringify_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    ta_binary64 value = input->value;
    switch ((ta_stringify_step)input->step) {
        case TA_STRINGIFY_GET: {
            ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){driver->locals[TA_STRINGIFY_HOLDER],
                driver->locals[TA_STRINGIFY_KEY], TA_STRINGIFY_GOT, &value});
            if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
            return ta_stringify_got(state, driver, value);
        }
        case TA_STRINGIFY_GOT: return ta_stringify_got(state, driver, value);
        case TA_STRINGIFY_TOJSON: {
            ta_binary64 item = ta_stringify_item(state, driver);
            if (!ta_callable(value)) return ta_stringify_replace(state, driver, item);
            return ta_driver_call(state, driver, &(ta_driver_call_spec){value, item, &driver->locals[TA_STRINGIFY_KEY], 1, TA_STRINGIFY_REPLACE});
        }
        case TA_STRINGIFY_REPLACE: return ta_stringify_replace(state, driver, value);
        case TA_STRINGIFY_UNBOX: return ta_stringify_unbox(state, driver, value);
        case TA_STRINGIFY_SERIALIZE: return ta_stringify_serialize(state, driver, value);
        case TA_STRINGIFY_ISARRAY: {
            ta_binary64 node = ta_stringify_top(state, driver, TA_STRINGIFY_NODE);
            if (ta_tag_kind(value.bits) == TA_BOOLEAN && ta_unpack_scalar(value) != 0) {
                ta_driver_got got = ta_driver_get(state, driver, &(ta_driver_read){node, ta_pack_value(TA_STRING, TA_FIELD_LENGTH),
                    TA_STRINGIFY_LENGTH, &value});
                if (got != TA_DRIVER_GET_VALUE) return got == TA_DRIVER_GET_REQUESTED;
                return ta_stringify_length(state, driver, value);
            }
            ta_binary64 list = driver->locals[TA_STRINGIFY_LIST];
            if (ta_tag_kind(list.bits) == TA_ARRAY) {
                value = list;
                break;
            }
            return ta_stringify_request(state, driver, &(ta_json_request){TA_NATIVE_STATIC_OBJECT_KEYS, &node, 1, TA_STRINGIFY_KEYED});
        }
        case TA_STRINGIFY_LENGTH: return ta_stringify_length(state, driver, value);
        case TA_STRINGIFY_KEYED: break;
        case TA_STRINGIFY_LOOP: return ta_stringify_loop(state, driver);
        case TA_STRINGIFY_PREPARE: return ta_stringify_prepare(state, driver);
        case TA_STRINGIFY_LIST_ISARRAY: return ta_stringify_list_isarray(state, driver, value);
        case TA_STRINGIFY_LIST_LENGTH: return ta_stringify_list_length(state, driver, value);
        case TA_STRINGIFY_LIST_GOT: case TA_STRINGIFY_LIST_ITEM: return ta_stringify_list_item(state, driver, value);
        case TA_STRINGIFY_LIST_HELD: return ta_stringify_list_item(state, driver, driver->locals[TA_STRINGIFY_KEY]);
        case TA_STRINGIFY_SPACE_GOT:
            driver->locals[TA_PREPARE_SPACE] = value;
            return ta_stringify_begin(state, driver);
        default: return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    }
    /* KEYED: the keys of the top frame's object. */
    const ta_array *list = ta_tag_kind(value.bits) == TA_ARRAY ? ta_array_at(state, ta_unpack_scalar(value)) : NULL;
    if (!list) return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
    uint32_t top = ta_stringify_depth(driver);
    if (!ta_stringify_set(state, driver, (ta_json_slot){top, TA_STRINGIFY_KEYS, value}) ||
        !ta_stringify_set(state, driver, (ta_json_slot){top, TA_STRINGIFY_EXTENT, {.number = list->length}})) return false;
    ta_driver_continue(driver, TA_STRINGIFY_LOOP);
    return true;
}


/* String.prototype.replace and replaceAll and RegExp.prototype[@@replace] with a replacement function
 * on the replace driver (TA_DRIVER_REPLACE): the matches are found in C first (builtin-string.c,
 * builtin-regexp.c), as @@replace collects its results before it calls anything; then each call is a
 * request through Function.prototype.apply, its value converted by ToString (String for an object,
 * a request), and the text is composed in C once every replacement is known. */
enum { TA_REPLACE_FUNCTION = 1, TA_REPLACE_TEXT, TA_REPLACE_CALLS, TA_REPLACE_RESULTS, TA_REPLACE_INDEX, TA_REPLACE_POSITION };
typedef enum { TA_REPLACE_CALL = 1, TA_REPLACE_CALLED, TA_REPLACE_CONVERTED } ta_replace_step;

static ta_binary64 ta_replace_element(ta_tinyscript_executor *state, ta_binary64 list, uint32_t index)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return (ta_binary64){.bits = array ? ta_array_element(state, array, index) : ta_tag_prefix(TA_VOID)};
}

static uint32_t ta_replace_count(ta_tinyscript_executor *state, ta_binary64 list)
{
    const ta_array *array = ta_array_at(state, ta_unpack_scalar(list));
    return array ? array->length : 0;
}

static void ta_replace_write(ta_tinyscript_executor *state, const ta_frame *driver, ta_writer *out)
{
    ta_string_view text;
    if (!ta_string_view_at(state, ta_unpack_scalar(driver->locals[TA_REPLACE_TEXT]), &text)) {
        out->failed = true;
        return;
    }
    size_t length = text.units.length / 2, next = 0;
    uint32_t count = ta_replace_count(state, driver->locals[TA_REPLACE_CALLS]);
    uint32_t at = (uint32_t)driver->locals[TA_REPLACE_POSITION].number;
    for (uint32_t i = 0; i < count; ++i) {
        ta_binary64 arguments = ta_replace_element(state, driver->locals[TA_REPLACE_CALLS], i);
        ta_string_view matched, replacement;
        double position = ta_replace_element(state, arguments, at).number;
        if (!ta_string_view_at(state, ta_unpack_scalar(ta_replace_element(state, arguments, 0)), &matched) ||
            !ta_string_view_at(state, ta_unpack_scalar(ta_replace_element(state, driver->locals[TA_REPLACE_RESULTS], i)), &replacement)) {
            out->failed = true;
            return;
        }
        size_t first = position > (double)length ? length : (size_t)position;
        if (first < next) continue;
        ta_write(out, (ta_bytes){text.units.data + 2 * next, 2 * (first - next)});
        ta_write(out, replacement.units);
        next = first + matched.units.length / 2;
    }
    if (next < length) ta_write(out, (ta_bytes){text.units.data + 2 * next, 2 * (length - next)});
}

/* The result: S with each match replaced, as a string. */
static bool ta_replace_finish(ta_tinyscript_executor *state, ta_frame *driver)
{
    ta_arena *arena = ta_heap_arena(state);
    size_t before = arena->used;
    ta_buffer *storage = ta_allocate(arena, sizeof *storage, _Alignof(ta_buffer));
    if (!storage) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
    size_t room = arena->capacity - arena->used;
    *storage = (ta_buffer){arena->data + arena->used, room, 0};
    for (;;) {
        ta_writer out = {storage, false};
        ta_replace_write(state, driver, &out);
        if (!out.failed) break;
        *storage = (ta_buffer){storage->data, room, 0};
        if (!ta_heap_room_grow(arena, storage)) return ta_runtime_error(state, TA_TINYSCRIPT_LIMIT);
        room = storage->capacity;
        storage->length = 0;
    }
    if (!ta_finish_string(state, storage, before)) return false;
    return ta_driver_return(state, driver, ta_pack_value(TA_STRING, ta_pop(state)));
}

/* The next call, or the result once every replacement is known. */
static bool ta_replace_call(ta_tinyscript_executor *state, ta_frame *driver)
{
    uint32_t index = (uint32_t)driver->locals[TA_REPLACE_INDEX].number;
    if (index >= ta_replace_count(state, driver->locals[TA_REPLACE_CALLS])) return ta_replace_finish(state, driver);
    const ta_binary64 arguments[2] = {ta_pack_value(TA_VOID, 0), ta_replace_element(state, driver->locals[TA_REPLACE_CALLS], index)};
    return ta_driver_call(state, driver, &(ta_driver_call_spec){ta_pack_value(TA_NATIVE, TA_NATIVE_PROTO_FUNCTION_APPLY),
        driver->locals[TA_REPLACE_FUNCTION], arguments, 2, TA_REPLACE_CALLED});
}

/* A replacement, a string: kept, and the next call. */
static bool ta_replace_keep(ta_tinyscript_executor *state, ta_frame *driver, ta_binary64 text)
{
    ta_binary64 results = driver->locals[TA_REPLACE_RESULTS];
    if (!ta_push_slot(state, results) || !ta_push_slot(state, (ta_binary64){.number = ta_replace_count(state, results)}) ||
        !ta_push_slot(state, text) || !ta_define_array_result(state)) return false;
    ta_drop(state, 1);
    driver->locals[TA_REPLACE_INDEX].number += 1;
    return ta_replace_call(state, driver);
}

bool ta_replace_steps(ta_tinyscript_executor *state, ta_frame *driver, const ta_driver_input *input)
{
    if (input->how == TA_DRIVER_INPUT_THREW) return ta_driver_throw(state, driver, input->value);
    ta_binary64 value = input->value;
    uint8_t kind = ta_tag_kind(value.bits);
    switch ((ta_replace_step)input->step) {
        case TA_REPLACE_CALL: return ta_replace_call(state, driver);
        case TA_REPLACE_CALLED:
            if (kind == TA_STRING) return ta_replace_keep(state, driver, value);
            if (kind == TA_SYMBOL) return ta_language_error(state, TA_ERROR_TYPEERROR, "Cannot convert a Symbol to a string");
            if (ta_object_type(kind)) /* ToString of an object: its own toString may be guest code. */
                return ta_json_native(state, driver, &(ta_json_request){TA_NATIVE_GLOBAL_STRING, &value, 1, TA_REPLACE_CONVERTED});
            if (!ta_value_string(state, value)) return false;
            return ta_replace_keep(state, driver, ta_pack_value(TA_STRING, ta_pop(state)));
        case TA_REPLACE_CONVERTED: return ta_replace_keep(state, driver, value);
    }
    return ta_runtime_error(state, TA_TINYSCRIPT_TRAP);
}

bool ta_replace_start(ta_tinyscript_executor *state, const ta_replace_request *request, bool *started)
{
    const ta_binary64 *frame = request->frame;
    ta_binary64 replace = frame[3];
    ta_replace_matches matches = {.text = frame[2], .all = request->id == TA_NATIVE_PROTO_STRING_REPLACEALL};
    *started = false; /* The call's frame stays on the stack, rooted, while the matches are found above it. */
    if (request->id == TA_NATIVE_PROTO_REGEXP_REPLACE) {
        if (!ta_regexp_replace_matches(state, frame[0], &matches)) return false;
    } else if (!ta_string_replace_matches(state, &(ta_method_call){request->id, frame[0], frame[2], replace}, &matches)) return false;
    if (!matches.started) return true;
    if (!ta_array_instruction(state, TA_INTRINSIC_ARRAY_NEW)) return false;
    ta_binary64 operands[TA_DRIVER_SLOTS - 1] = {
        [TA_REPLACE_FUNCTION - 1] = replace, [TA_REPLACE_TEXT - 1] = matches.text, [TA_REPLACE_CALLS - 1] = matches.calls,
        [TA_REPLACE_RESULTS - 1] = ta_pack_value(TA_ARRAY, ta_pop(state)), [TA_REPLACE_INDEX - 1] = {.number = 0},
        [TA_REPLACE_POSITION - 1] = {.number = matches.position_at},
    };
    state->hot.value_count = request->base;
    if (!ta_driver_start(state, &(ta_driver_start_spec){.kind = TA_DRIVER_REPLACE, .operands = operands,
            .count = TA_DRIVER_SLOTS - 1, .truth_result = request->truth_result})) return false;
    ta_driver_continue(ta_frame_top(state), TA_REPLACE_CALL);
    *started = true;
    return true;
}
